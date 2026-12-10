#!/usr/bin/env python3
"""Independently check A41 candidate identities, then compile a NON-SHIPPED binding.
Official DDIE chainage differences corroborate OSM directed geometry; a name
or an old OSM price alone can never activate a charge.
"""
import argparse
import csv
import hashlib
import heapq
import importlib.util
import json
import math
from pathlib import Path
import re
import sys
import urllib.request

ROOT=Path(__file__).resolve().parents[1]
CONFIG=ROOT/"tools/toll-binding-config"
ASSETS=ROOT/"android/native-app/src/main/assets"
SOURCE="https://download.geofabrik.de/europe/portugal-latest.osm.pbf"
SEED=ASSETS/"toll-bindings/Portugal/mainland.csv"


def sha(path):
    with path.open("rb") as f:return hashlib.file_digest(f,"sha256").hexdigest()


def require(value,message):
    if not value:raise ValueError(message)


def download(url,path,limit):
    req=urllib.request.Request(url,headers={"User-Agent":"Atlas-A41-Physical-Review/1.0"})
    with urllib.request.urlopen(req,timeout=120) as r,path.open("wb") as w:
        size=0
        while chunk:=r.read(1024*1024):
            size+=len(chunk)
            require(size<=limit,"Source download exceeds limit")
            w.write(chunk)


def metres(a,b):
    p,q=math.radians(a[0]),math.radians(b[0])
    h=math.sin((p-q)/2)**2+math.cos(p)*math.cos(q)*math.sin(math.radians(a[1]-b[1])/2)**2
    return 12742000*math.asin(math.sqrt(min(1,max(0,h))))


def mainline_path(edges,start,end,limit=9000):
    """Shortest directed mainline witness. No interchange/nearest-road hopping."""
    queue=[(0.,start)]
    cost={start:0.};previous={}
    while queue:
        length,n=heapq.heappop(queue)
        if length!=cost[n]:continue
        if n==end:
            ways=set()
            while n!=start:
                n,w=previous[n];ways.add(w)
            return length,ways
        for to,weight,way in edges.get(n,()):
            value=length+weight
            if value<=limit and value<cost.get(to,float("inf")):
                cost[to]=value;previous[to]=(n,way);heapq.heappush(queue,(value,to))
    return None


def check_identities(config,census,tariffs):
    require(config["schemaVersion"]==1 and config["country"]=="Portugal" and
            config["status"]=="candidate-only" and config["road"]=="A41","Invalid candidate scope")
    stations=config["stations"]
    require([s["number"] for s in stations]==list(range(3,10)),"Incomplete seven-facility candidate list")
    ids=[i for s in stations for i in s["nodes"]]
    require(len(ids)==len(set(ids))==14,"Missing/duplicate directed candidate")
    points={p["id"]:p for p in census["chargeCandidates"]}
    require(len(points)==735 and set(ids)<=points.keys(),"Candidate not in retained census")
    for s in stations:
        key=f"ascendi:grande-porto:{s['number']:02d}"
        require(key in tariffs and tariffs[key]["road"]=="A41","Missing official fixed tariff")
        require([float(tariffs[key][f"class{i}"]) for i in range(1,5)]==s["prices"],"Official price mismatch")
        require(len(s["nodes"])==2 and [d["direction"] for d in s["devices"]]==["O/E","E/O"],"Invalid directional DDIE pair")
        require(all(points[n]["tags"].get("highway")=="toll_gantry" for n in s["nodes"]),"Not physical gantry candidates")
    require(len({d["id"] for s in stations for d in s["devices"]})==14,"Duplicate official DDIE")
    return points


def capture(pbf,approved):
    import osmium
    class Mainline(osmium.SimpleHandler):
        def __init__(self):super().__init__();self.ways={};self.gates={}
        def node(self,n):
            if n.location.valid() and (n.tags.get("highway")=="toll_gantry" or n.tags.get("barrier")=="toll_booth"):
                self.gates[n.id]={"id":n.id,"lat":n.location.lat,"lon":n.location.lon,"tags":dict(n.tags)}
        def way(self,w):
            tags=dict(w.tags)
            refs={re.sub(r"\s+","",x).upper() for x in re.split("[;,/]",tags.get("ref",""))}
            if "A41" not in refs or tags.get("highway")!="motorway":return
            if tags.get("oneway")!="yes" or tags.get("access") in ("private","no") or tags.get("motor_vehicle") in ("private","no"):return
            self.ways[w.id]={"id":w.id,"version":w.version,"nodes":[n.ref for n in w.nodes],"tags":tags}
    h=Mainline();h.apply_file(str(pbf),locations=False)
    require(set(approved)<=h.gates.keys(),"Retained candidate no longer exists as collection node")
    wanted={n for w in h.ways.values() for n in w["nodes"]}
    class Coordinates(osmium.SimpleHandler):
        def __init__(self):super().__init__();self.points={}
        def node(self,n):
            if n.id in wanted and n.location.valid():self.points[n.id]=[n.location.lat,n.location.lon]
    c=Coordinates();c.apply_file(str(pbf),locations=False)
    require(set(c.points)==wanted,"Incomplete original A41 geometry")
    return h.ways,c.points,h.gates


def directed_witness(config,ways,coordinates,gates):
    edges={}
    for w in ways.values():
        for a,b in zip(w["nodes"],w["nodes"][1:]):
            edges.setdefault(a,[]).append((b,metres(coordinates[a],coordinates[b]),w["id"]))
    stations=config["stations"]
    import itertools
    # Assign direction by a continuous ordered carriageway witness, NOT by
    # longitude or the order of the candidate list. Only one solution accepted.
    solutions=[]
    for east in itertools.product(*(s["nodes"] for s in stations)):
        west=[next(n for n in s["nodes"] if n!=v) for s,v in zip(stations,east)]
        used=set();measurements=[]
        for direction,nodes,index in [("O/E",list(east),0),("E/O",west,1)]:
            indices=range(6) if index==0 else range(5,-1,-1)
            for i in indices:
                a,b=(nodes[i],nodes[i+1]) if index==0 else (nodes[i+1],nodes[i])
                km=abs(stations[i+1]["devices"][index]["km"]-stations[i]["devices"][index]["km"])
                expected=1000*km
                match=mainline_path(edges,a,b,expected+500)
                if not match or abs(match[0]-expected)>max(180,expected*.08):break
                used.update(match[1]);measurements.append(dict(direction=direction,fromNode=a,toNode=b,
                    measuredMeters=round(match[0],2),officialChainageDeltaMeters=round(expected,2)))
            else:continue
            break
        else:solutions.append((east,west,used,measurements))
    require(len(solutions)==1,"No unique directed chainage witness; keep A41 unconfirmed")
    east,west,used,measurements=solutions[0]
    approved={n for s in stations for n in s["nodes"]}
    # Include the complete original gate-bearing ways, even before/after
    # the outer two gates. Never select adjacent ramps or other motorway refs.
    used.update(w["id"] for w in ways.values() if approved.intersection(w["nodes"]))
    chosen=[ways[w] for w in sorted(used)]
    nodes={n for w in chosen for n in w["nodes"]}
    require(set(gates)&nodes==approved,"Unexpected or missing collection point in reviewed source corridor")
    identities=[]
    for s,a,b in zip(stations,east,west):
        for index,node in enumerate((a,b)):
            identities.append(dict(osmNode=node,chargeId=f"ascendi:grande-porto:{s['number']:02d}",
                **s["devices"][index],coordinates=coordinates[node]))
    return chosen,nodes,identities,measurements


def same_graph_bindings(candidate, shipped):
    # The compiler uses integer edge IDs. The persisted JSON proof uses
    # strings for object keys. Crossing identities have identical types.
    return (candidate["crossings"] == shipped["crossings"]
            and {str(edge) for edge in candidate["edgeWitnesses"]} == shipped["edgeWitnesses"].keys())


def retained_capture():
    """Replay the immutable original geometry of the adopted A41 stage."""
    source_path=CONFIG/"portugal-a41-fixed.source.json"
    review=json.loads((CONFIG/"portugal-a41-fixed.json").read_text())
    require(review["reviewed"] is True and review["country"]=="Portugal","Invalid retained A41 review")
    require(sha(source_path)==review["sourceSha256"],"Retained A41 geometry hash mismatch")
    source=json.loads(source_path.read_text())
    require(source["country"]=="Portugal" and source["schemaVersion"]==1,"Invalid retained A41 source")
    ways={w["id"]:w for w in source["ways"]}
    coordinates={int(n):p for n,p in source["coordinates"].items()}
    gates={g["id"]:g for g in source["chargeCandidates"]}
    require(len(ways)==len(source["ways"]) and len(gates)==len(source["chargeCandidates"]),"Duplicate retained geometry identity")
    require(set(ways)==set(review["wayIds"]) and set(gates)=={int(n) for n in review["chargePoints"]},"Retained A41 review scope differs")
    for w in ways.values():
        tags=w["tags"]
        refs={re.sub(r"\s+","",x).upper() for x in re.split("[;,/]",tags.get("ref",""))}
        require("A41" in refs and tags.get("highway")=="motorway" and tags.get("oneway")=="yes","Invalid retained directed motorway")
        require(tags.get("access") not in ("private","no") and tags.get("motor_vehicle") not in ("private","no"),"Restricted retained motorway")
        require(set(w["nodes"])<=coordinates.keys(),"Incomplete retained geometry")
    return ways,coordinates,gates,source["sourceSha256"]


def run(graph,pbf,output):
    output.mkdir(parents=True,exist_ok=True)
    config=json.loads((CONFIG/"portugal-a41-device-candidates.json").read_text())
    census_path=CONFIG/"portugal-cascais-approaches.source.json"
    require(sha(census_path)==config["candidateCensusSha256"],"Census hash mismatch")
    census=json.loads(census_path.read_text())
    tariffs={r["charge"]:r for r in csv.DictReader(
        (l for l in (ASSETS/"toll-charges/Portugal.csv").read_text().splitlines() if not l.startswith("#")),delimiter=";")}
    points=check_identities(config,census,tariffs)
    approved={n for s in config["stations"] for n in s["nodes"]}
    if pbf is None:
        ways,coordinates,gates,source_digest=retained_capture()
        require(set(gates)==approved,"Retained physical candidates differ")
    else:
        ways,coordinates,gates=capture(pbf,approved)
        source_digest=sha(pbf)
    for n in approved:
        require(metres((points[n]["lat"],points[n]["lon"]),coordinates[n])<=2,
                f"Collection point {n} has moved since retained source; review historical geometry")
    chosen,nodes,identities,measurements=directed_witness(config,ways,coordinates,gates)
    # This file is a *candidate* compiler input. Reviewed=True enables the
    # geometry verifier only in the isolated audit directory; no shipped file
    # is modified, and promotion requires independent review of the artifact.
    source=dict(schemaVersion=1,country="Portugal",source=SOURCE,sourceSha256=source_digest,
        attribution="OpenStreetMap contributors, ODbL; Geofabrik extract",
        ways=chosen,coordinates={str(n):coordinates[n] for n in sorted(nodes)},
        chargeCandidates=[gates[n] for n in sorted(approved)])
    sp=output/"portugal-a41-candidate.source.json";sp.write_text(json.dumps(source,indent=2,ensure_ascii=False)+"\n")
    spec=importlib.util.spec_from_file_location("fixed",ROOT/"tools/build-fixed-toll-corridors.py")
    compiler=importlib.util.module_from_spec(spec);spec.loader.exec_module(compiler)
    seed=SEED
    catalog=CONFIG/"portugal-fixed-corridors.json"
    adopted="portugal-a41-fixed.json"
    is_adopted=any(entry['review']==adopted for entry in json.loads(catalog.read_text())['corridors'])
    if is_adopted:
        # Rebuild the graph-bound predecessor when the facility is already in
        # the shipping bindings. The independent audit must not add it twice.
        before,_=compiler.generate_catalog(graph,catalog,stop_before=adopted)
        seed=output/"a41-audit-predecessor.csv"
        seed.write_text(before)
    review=dict(schemaVersion=1,country="Portugal",region="portugal",partition="mainland",
        reviewed=True,geometrySimplificationMeters=2.0,allowedHighways=["motorway"],
        sourceSha256=sha(sp),seedSha256=sha(seed),scope="Candidate-only A41 mainline; directed DDIE chainage witness",
        wayIds=[w["id"] for w in chosen],chargePoints={str(x["osmNode"]):x["chargeId"] for x in identities},
        sources=[config["officialIdentitySource"],config["officialPriceSource"],config["officialMapSource"]],
        identityWitness=identities,chainageWitness=measurements)
    rp=output/"portugal-a41-candidate.review.json";rp.write_text(json.dumps(review,indent=2,ensure_ascii=False)+"\n")
    # Keep useful identity evidence even if the historical graph cannot match
    # the latest source geometry.
    (output/"identity-witness.json").write_text(json.dumps(dict(status="candidate-only",identities=identities,chainages=measurements),indent=2)+"\n")
    candidate,report=compiler.generate(graph,rp,sp,seed)
    require({x["osmNodeId"] for x in report["crossings"]}==approved and len(report["crossings"])==14,
            "Incomplete directed graph binding")
    require(set(x["chargeId"] for x in report["crossings"])=={f"ascendi:grande-porto:{i:02d}" for i in range(3,10)},
            "Unexpected fixed tariff identity")
    if is_adopted:
        shipped=json.loads((ROOT/"docs/data/issue-2/a41-fixed-proof.json").read_text())
        require(same_graph_bindings(report,shipped),
                "Refreshed A41 evidence differs from the shipped A41 graph bindings")
    for kind,additional in (("crossing;",14),("network;",0)):
        old=[l for l in seed.read_text().splitlines() if l.startswith(kind)]
        new=[l for l in candidate.splitlines() if l.startswith(kind)]
        require(new[:len(old)]==old and len(new)==len(old)+additional,"Existing paid evidence changed: "+kind)
    (output/"Portugal-mainland.candidate.csv").write_text(candidate)
    (output/"geometry-proof.json").write_text(json.dumps(report,indent=2)+"\n")
    print(json.dumps(dict(status="candidate-only",mappedDevices=len(identities),mappedFacilities=7,
        newCoveredEdges=report["additionalCoveredEdges"],sourceSha256=sha(sp),reviewSha256=sha(rp),
        candidateSha256=report["bindingsSha256"],identityWitness=identities,chainageWitness=measurements,
        crossings=report["crossings"]),ensure_ascii=False),flush=True)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--graph",type=Path,required=True)
    p.add_argument("--output",type=Path,required=True)
    mode=p.add_mutually_exclusive_group()
    mode.add_argument("--pbf",type=Path)
    mode.add_argument("--retained",action="store_true",help="Reproduce the reviewed source snapshot without live OSM download")
    a=p.parse_args()
    a.output.mkdir(parents=True,exist_ok=True)
    if a.retained:
        pbf=None
    elif a.pbf is None:
        pbf=Path("/tmp/atlas-a41-portugal.osm.pbf")
        md5=Path("/tmp/atlas-a41-portugal.md5")
        # Geofabrik rotates the latest extract and its checksum independently.
        # Retry the complete pair; never accept an unchecked or mixed snapshot.
        import time
        for attempt in range(3):
            try:
                download(SOURCE+".md5",md5,4096)
                expected=md5.read_text().split()[0]
                require(bool(re.fullmatch("[a-f0-9]{32}",expected)),"Invalid source checksum")
                download(SOURCE,pbf,1500*1024*1024)
                with pbf.open("rb") as f:actual=hashlib.file_digest(f,"md5").hexdigest()
                require(actual==expected,"Source changed during download")
                break
            except (OSError,ValueError,IndexError) as error:
                pbf.unlink(missing_ok=True)
                md5.unlink(missing_ok=True)
                if attempt==2:raise
                print(f"A41 source attempt {attempt+1}/3 failed: {error}; retrying complete snapshot",flush=True)
                time.sleep(10*(attempt+1))
    else:pbf=a.pbf
    run(a.graph,pbf,a.output)
