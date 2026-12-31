#!/usr/bin/env python3
"""Deterministic stratified graph samples; compare strict and automatic local policy."""
import argparse
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
from decimal import Decimal
import csv
import hashlib
import json
import math
import mmap
from pathlib import Path
import random
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / "android/native-app/src/main/assets"
FILES = ("nodes.bin","edges.bin","geometry.bin","roads.bin","strings.bin","restrictions.bin","spatial-index.bin")
FIELDS = ("points","edgeIndexes","maneuvers","distanceMeters","durationSeconds","visualProtectedPoints")
SEED = 20261208
HEADER = ["id","fromLat","fromLon","toLat","toLon","class","expectedPricing","expectedAmount"]


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()


def rows(path):
    return list(csv.DictReader((l for l in path.read_text().splitlines() if l and not l.startswith("#")),delimiter=";"))


def distance(a,b):
    return math.hypot((a[0]-b[0])*111.2,(a[1]-b[1])*111.2*math.cos(math.radians((a[0]+b[0])/2)))


def sample(graph,expanded=False,seed=SEED):
    rng=random.Random(seed)
    by_zone=defaultdict(list)
    with (graph/"nodes.bin").open("rb") as nf, (graph/"edges.bin").open("rb") as ef:
        with mmap.mmap(nf.fileno(),0,access=mmap.ACCESS_READ) as n, mmap.mmap(ef.fileno(),0,access=mmap.ACCESS_READ) as e:
            count=struct.unpack_from("<I",n,8)[0]
            base=20+(count+1)*4
            # Random real drivable residential nodes, not fabricated endpoints.
            for index in rng.sample(range(count),min(count,180000)):
                lat,lon,component=struct.unpack_from("<ffI",n,16+index*12)
                if not 36.8<=lat<=42.3 or not -9.7<=lon<=-6:continue
                start,end=struct.unpack_from("<II",e,20+index*4)
                if not any((struct.unpack_from("<I",e,base+i*20+8)[0]>>24)&0x7f==6 and
                        struct.unpack_from("<I",e,base+i*20+12)[0]&0x20000000 for i in range(start,end)):
                    continue
                zone=(int((lat-36.8)/1.1),int((lon+9.7)/1.0))
                if len(by_zone[zone])<600:by_zone[zone].append((lat,lon,component))
    zones=sorted(z for z,p in by_zone.items() if len(p)>=20)
    if len(zones)<8:raise ValueError("Insufficient geographically distributed actual graph nodes")
    out=[];seen=set()
    pool=[p for z in zones for p in by_zone[z]]
    def pick(label,a_pool,b_pool,lo,hi,number):
        for _ in range(12000):
            a,b=rng.choice(a_pool),rng.choice(b_pool)
            key=(a,b)
            if a[2]!=b[2] or key in seen or not lo<=distance(a,b)<=hi:continue
            seen.add(key)
            i=len(out)
            out.append([f"{label}-{i:03d}",a[0],a[1],b[0],b[1],1+i%4,"sample","null"])
            number-=1
            if number==0:return
        raise ValueError("Unable to sample connected "+label)
    # One local and one regional trip per populated mainland zone.
    for zone in zones:
        pick("local",by_zone[zone],by_zone[zone],.2,8,3 if expanded else 1)
        pick("regional",by_zone[zone],pool,15,80,3 if expanded else 1)
    pick("intercity",pool,pool,80,180,24 if expanded else 12)
    return out,zones


def quote(binary,graph,bindings,digests,cases,strict,workers=4):
    with tempfile.TemporaryDirectory() as temp:
        def run(worker):
            file=Path(temp)/f"{worker}.csv"
            with file.open("w") as stream:
                writer=csv.writer(stream,delimiter=";");writer.writerow(HEADER);writer.writerows(cases[worker::workers])
            command=[str(binary.resolve()),str(graph.resolve()),"Portugal",
                str(ASSETS/"tolls/Portugal.csv"),str(ASSETS/"toll-charges/Portugal.csv"),
                str(bindings),str(digests.resolve()),str(file),
                str(ASSETS/"toll-fares/Portugal.csv"),"--sample"]
            if strict:command.append("--strict-local")
            return json.loads(subprocess.check_output(command,text=True,timeout=900))
        with ThreadPoolExecutor(max_workers=workers) as executor:
            data=[r for group in executor.map(run,range(workers)) for r in group]
    if len(data)!=len(cases) or {r["id"] for r in data}!={c[0] for c in cases}:
        raise ValueError("Missing or repeated random route case")
    return {r["id"]:r for r in data}


def verify_published(route,fixed,fares):
    cls="class"+str(route["tollVehicleClass"])
    for charge in route.get("confirmedFixedTollCharges",[]):
        if charge["chargeId"] not in fixed or Decimal(str(charge["amount"]))!=Decimal(fixed[charge["chargeId"]][cls]):
            raise ValueError("Invalid individually confirmed fixed charge")
    for charge in route.get("confirmedTicketCharges",[]):
        key=tuple(charge["chargeId"].rsplit(":",2))
        if (route["tollPricing"]=="exact" or route.get("tollFreeVerified") or
                charge["pricing"]!="exact" or key not in fares or
                Decimal(str(charge["amount"]))!=Decimal(fares[key][cls])):
            raise ValueError("Invalid individually confirmed ticket")
    if route["tollPricing"]!="exact":return
    total=Decimal(0)
    for charge in route["tollRoads"]:
        ident=charge["chargeId"]
        if not ident:
            if route.get("tollFreeVerified") and route["tollAmount"]==0:continue
            raise ValueError("Exact paid quote without published charge identity")
        if ident in fixed:
            amount=fixed[ident][cls]
        else:
            amount=fares[tuple(ident.rsplit(":",2))][cls]
        if charge["pricing"]!="exact" or Decimal(str(charge["amount"]))!=Decimal(amount):
            raise ValueError("Exact crossing differs from published tariff")
        total+=Decimal(amount)
    if total!=Decimal(str(route["tollAmount"])):
        raise ValueError("Exact total differs from independently summed published rows")
    if not route.get("tollFreeVerified") and route["tollUnreviewedEdges"]:
        raise ValueError("Incomplete route promoted to exact")


def status(route):
    return "verifiedFree" if route.get("tollFreeVerified") else route["tollPricing"]


def check_promotions(graph, bindings, strict, automatic):
    """Independently veto new totals that cross uncovered toll/electronic flags."""
    covered = set()
    for line in bindings.read_text().splitlines():
        if line.startswith("coverage;"):
            covered.add(int(line.split(";")[1]))
    with (graph/"edges.bin").open("rb") as ef, (graph/"roads.bin").open("rb") as rf:
        with mmap.mmap(ef.fileno(),0,access=mmap.ACCESS_READ) as edges, mmap.mmap(rf.fileno(),0,access=mmap.ACCESS_READ) as roads:
            base = 20 + 4*(1 + struct.unpack_from("<I",edges,8)[0])
            for ident, record in automatic.items():
                if record.get("unroutable"):
                    continue
                route = record["after"]
                if status(route) not in ("verifiedFree","exact") or status(route)==status(strict[ident]["after"]):
                    continue
                if route["tollUnreviewedEdges"] or not route["tollGeometryVerified"]:
                    raise ValueError("Incomplete automatic promotion: "+ident)
                for edge in route["edgeIndexes"]:
                    if edge in covered:
                        continue
                    road = struct.unpack_from("<I",edges,base+20*edge+16)[0]
                    flags = struct.unpack_from("<I",roads,16+36*road+32)[0]
                    if flags & 12:
                        raise ValueError(f"Unreviewed charging flag on {ident} edge {edge}")


def audit(binary,graph,output,expanded=False,seed=SEED):
    output.mkdir(parents=True,exist_ok=True)
    bindings=ASSETS/"toll-bindings/Portugal/mainland.csv"
    digests={k:sha(graph/k) for k in FILES}
    expected=dict(l[8:].split("=",1) for l in bindings.read_text().splitlines() if l.startswith("# graph."))
    if digests!=expected:raise ValueError("Actual graph identity differs from bindings")
    digestfile=output/"graph-digests.csv"
    digestfile.write_text("".join(f"{k};{v}\n" for k,v in digests.items()))
    cases,zones=sample(graph,expanded,seed)
    print("Random sample:",len(cases),"cases across",len(zones),"zones",flush=True)
    strict=quote(binary,graph,bindings,digestfile,cases,True)
    automatic=quote(binary,graph,bindings,digestfile,cases,False)
    (output/"strict-routes.json").write_text(json.dumps(strict)+"\n")
    (output/"automatic-routes.json").write_text(json.dumps(automatic)+"\n")
    check_promotions(graph,bindings,strict,automatic)
    fixed={r["charge"]:r for r in rows(ASSETS/"toll-charges/Portugal.csv")}
    fares={(r["network"],r["entry"],r["exit"]):r for r in rows(ASSETS/"toll-fares/Portugal.csv")}
    counts=Counter();before_counts=Counter();after_counts=Counter();records=[]
    for case in cases:
        ident=case[0];old,new=strict[ident],automatic[ident]
        if old.get("unroutable") or new.get("unroutable"):
            if old!=new:raise ValueError("Policy changed route availability")
            counts["unroutable"]+=1;records.append(dict(id=ident,status="unroutable"));continue
        for field in FIELDS:
            if not old["before"][field]==old["after"][field]==new["before"][field]==new["after"][field]:
                raise ValueError("Policy changed navigation "+ident+": "+field)
        a,b=old["after"],new["after"]
        verify_published(a,fixed,fares);verify_published(b,fixed,fares)
        if a["tollUnreviewedEdges"]<b["tollUnreviewedEdges"]:
            raise ValueError("New local policy lost existing evidence")
        if a["tollUnreviewedEdges"]-b["tollUnreviewedEdges"]!=b["tollAutomaticLocalEdges"]:
            raise ValueError("Automatic local evidence accounting mismatch")
        if status(a) in ("exact","verifiedFree") and (status(a)!=status(b) or a["tollAmount"]!=b["tollAmount"]):
            raise ValueError("Previously confirmed price changed")
        before_counts[status(a)]+=1;after_counts[status(b)]+=1
        counts["routable"]+=1;counts["automaticallyClassifiedTraversals"]+=b["tollAutomaticLocalEdges"]
        if b.get("confirmedTicketCharges"):counts["withPartialTicket"]+=1
        if status(a)!=status(b):counts["statusChanged"]+=1
        records.append(dict(id=ident,before=status(a),after=status(b),amount=b["tollAmount"],
            automaticLocalEdges=b["tollAutomaticLocalEdges"],remainingUnreviewedEdges=b["tollUnreviewedEdges"],
            firstBlockingEdge=b["firstUnreviewedTollEdge"],reason=b["tollPricingReason"]))
    if counts["routable"]<len(cases)*.85 or counts["automaticallyClassifiedTraversals"]==0:
        raise ValueError("Insufficient real routes or no exercised local classification")
    report=dict(scope="Deterministic stratified real mainland graph sample; not an independent nationwide journey-price oracle",
        seed=seed,graphDigests=digests,zones=zones,total=len(cases),counts=dict(counts),
        strict=dict(before_counts),automatic=dict(after_counts),navigationUnchanged=True,cases=records)
    (output/"summary.json").write_text(json.dumps(report,indent=2)+"\n")
    print(json.dumps({k:v for k,v in report.items() if k!="cases"},ensure_ascii=False),flush=True)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--binary",required=True,type=Path);p.add_argument("--graph",required=True,type=Path);p.add_argument("--output",required=True,type=Path)
    p.add_argument("--expanded",action="store_true",help="Three local and regional trips per populated zone, plus 24 intercity trips")
    p.add_argument("--seed",type=int,default=SEED)
    a=p.parse_args();audit(a.binary,a.graph,a.output,a.expanded,a.seed)
