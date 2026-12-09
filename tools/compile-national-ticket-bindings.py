#!/usr/bin/env python3
"""One mainland batch: tariff IDs -> official station groups -> source ways ->
directed graph crossings -> network topology. Outputs candidate evidence only.

Current OSM and historical official station coordinates are never sufficient
on their own to activate a fare. Existing production rows are immutable here.
"""
import argparse
import csv
from collections import Counter, defaultdict
import hashlib
import json
import math
from pathlib import Path
import re
import urllib.request


ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT / "tools/toll-binding-config"
ASSETS = ROOT / "android/native-app/src/main/assets"
BINDINGS = ASSETS / "toll-bindings/Portugal/mainland.csv"
CENSUS = CONFIG / "portugal-cascais-approaches.source.json"
SOURCE_SHA = "720c89ba17944888775d4da6ab9bbb88410fdeb03e0f11a1264b06ff0bc5585b"
BRISA = ROOT / "docs/data/toll-evidence/Portugal/2026-11-08/brisa-ddie-physical-only.pdf"
BRISAL = "https://www.imt-ip.pt/wp-content/uploads/IMTT/Portugues/InfraestruturasRodoviarias/SistemadeIdentificacaoEletronicadeVeiculos/Documents/Listagem_DDIEs_Concessao_LitoralCentro_BRISAL.pdf"
OSM = "https://download.geofabrik.de/europe/portugal-latest.osm.pbf"
FILES = ("nodes.bin","edges.bin","geometry.bin","roads.bin","strings.bin","restrictions.bin","spatial-index.bin")


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def require(ok, message):
    if not ok:
        raise ValueError(message)


def write(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2)+"\n")


def download(url, path, limit):
    req = urllib.request.Request(url, headers={"User-Agent":"Atlas-Station-Registry/1.0"})
    with urllib.request.urlopen(req, timeout=120) as r, path.open("wb") as w:
        size = 0
        while chunk := r.read(1024*1024):
            size += len(chunk)
            require(size <= limit, "Source exceeded download limit")
            w.write(chunk)


def metres(a, b):
    # Local station comparisons only, never the geometry proof tolerance.
    return math.hypot((a[0]-b[0])*111320, (a[1]-b[1])*111320*
                      math.cos(math.radians((a[0]+b[0])/2)))


def parse_device_row(words, operator, page):
    """The IMT DDIE documents use a device ID, not a lane-specific GPS point."""
    if not words or not re.fullmatch(r"\d{7}", words[0]):
        return None
    require(len(words) in (4, 6), "Unrecognised DDIE row: "+str(words))
    ident, road, role, km = words[:4]
    require(role in ("Entrada","Saída"), "Unrecognised DDIE direction")
    location = None
    if len(words) == 6:
        require(all(re.fullmatch(r"\d+(?:\.\d{3})*", v) for v in words[4:]),
                "Unrecognised DDIE projected coordinates")
        east, north = (int(v.replace(".","")) for v in words[4:])
        if east and north:
            location = [east, north]
    return dict(device=ident, code=ident[:4], operator=operator, road=road,
                role="entry" if role=="Entrada" else "exit",
                chainage=km, projected=location, page=page)


def device_rows(path, operator):
    import pymupdf
    data = []
    with pymupdf.open(path) as doc:
        for i, page in enumerate(doc):
            # Reconstruct table rows using physical row positions, not PDF
            # extraction stream order (each cell may be a separate block).
            groups = []
            for w in sorted(page.get_text("words"), key=lambda w:((w[1]+w[3])/2,w[0])):
                y = (w[1]+w[3])/2
                if not groups or abs(y-groups[-1][0])>2.5:
                    groups.append((y, []))
                groups[-1][1].append(w)
            for _, row in groups:
                words = [w[4] for w in sorted(row, key=lambda w:w[0])]
                device = parse_device_row(words, operator, i+1)
                if device:
                    data.append(device)
    require(data and len({d["device"] for d in data})==len(data),
            "Missing/duplicate device identities in "+str(path))
    return data


def official_registry(brisal_pdf):
    from pyproj import Transformer
    transform = Transformer.from_crs(32629,4326,always_xy=True)
    devices = device_rows(BRISA,"Brisa")+device_rows(brisal_pdf,"Brisal")
    groups = defaultdict(list)
    for d in devices:
        p = d["projected"]
        if p:
            lon,lat = transform.transform(*p)
            d["coordinateHypothesis"] = [lat,lon] if 36<=lat<=43 and -10<=lon<=-6 else None
        else:
            d["coordinateHypothesis"] = None
        groups[d["code"]].append(d)
    require(len(groups)>=40, "Incomplete official station group extraction")
    names = json.loads((ROOT/"docs/data/toll-candidates/Portugal.audit.json").read_text())["stations"]
    fares = list(csv.DictReader((l for l in (ASSETS/"toll-fares/Portugal.csv").read_text().splitlines()
                                 if l and not l.startswith("#")),delimiter=";"))
    expected = defaultdict(set)
    for row in fares:
        for role in ("entry","exit"):
            expected[row["network"],row[role]].add(role)
    # Check the coordinate interpretation against independent, previously
    # proven physical station nodes. This is a hypothesis, not a CRS claim.
    a1 = json.loads((CONFIG/"portugal-a1-coimbra-fatima.json").read_text())
    source = json.loads((CONFIG/"portugal-a1-coimbra-fatima.source.json").read_text())
    calibration = {}
    for node, event in a1["chargePoints"].items():
        code = event.rsplit(":",1)[1]
        point = source["coordinates"][node]
        loc = [d["coordinateHypothesis"] for d in groups.get(code,[]) if d["coordinateHypothesis"]]
        if loc:
            calibration[code] = min(calibration.get(code,float("inf")),min(metres(point,p) for p in loc))
    require(sum(v<750 for v in calibration.values())>=8,
            "Official coordinate projection failed known-station calibration")
    registry = {}
    for (network,code),roles in sorted(expected.items()):
        registry[network+":"+code] = dict(network=network,stationId=code,
            names=names.get(code,[]),requiredRoles=sorted(roles),
            devices=groups.get(code,[]) if network=="brisa-published" else [],
            mappedRoles=[],candidates=[])
    return registry, groups, dict(sourceHashes={"Brisa":sha(BRISA),"Brisal":sha(brisal_pdf)},
        deviceCount=len(devices),coordinateHypothesis="EPSG:32629, calibrated but not declared by source",
        calibrationMeters=calibration)


def capture(pbf, retained):
    """Extract all original gate-bearing ways once. No road-name matching."""
    import osmium
    class Gates(osmium.SimpleHandler):
        def __init__(self):
            super().__init__();self.points={};self.ways={}
        def node(self,n):
            if n.location.valid() and (n.tags.get("barrier")=="toll_booth" or n.tags.get("highway")=="toll_gantry"):
                p=(n.location.lat,n.location.lon)
                if 36<=p[0]<=43 and -10<=p[1]<=-6:
                    self.points[n.id]=dict(id=n.id,lat=p[0],lon=p[1],tags=dict(n.tags))
        def way(self,w):
            nodes=[n.ref for n in w.nodes]
            if not any(n in retained or n in self.points for n in nodes):return
            tags=dict(w.tags)
            if tags.get("highway") not in ("motorway","motorway_link","trunk","trunk_link",
                                           "primary","primary_link","secondary","secondary_link",
                                           "tertiary","tertiary_link","residential","service","unclassified"):return
            if tags.get("oneway") not in ("yes","-1"):return
            if tags.get("access") in ("private","no") or tags.get("motor_vehicle") in ("private","no"):return
            if tags["oneway"]=="-1":nodes.reverse()
            self.ways[w.id]=dict(id=w.id,version=w.version,nodes=nodes,tags=tags)
    g=Gates();g.apply_file(str(pbf),locations=False)
    wanted={n for w in g.ways.values() for n in w["nodes"]}
    class Coordinates(osmium.SimpleHandler):
        def __init__(self):super().__init__();self.values={}
        def node(self,n):
            if n.id in wanted and n.location.valid():self.values[n.id]=(n.location.lat,n.location.lon)
    c=Coordinates();c.apply_file(str(pbf),locations=False)
    require(set(c.values)==wanted,"Incomplete original collection way coordinates")
    return g.points,g.ways,c.values


def run_native(binary, graph, mode, request, response):
    import subprocess
    subprocess.run([str(binary.resolve()), str(graph.resolve()), mode,
                    str(request), str(response)], check=True)
    with response.open() as stream:
        return [json.loads(line) for line in stream if line.strip()]


def geometry_candidates(binary, graph, retained, current, ways, coordinates, output):
    all_points={**current,**retained}
    stable={n for n in current if n not in retained or metres(
        (current[n]["lat"],current[n]["lon"]),(retained[n]["lat"],retained[n]["lon"]))<=2}
    request=output/"native-geometry-input.txt"
    with request.open("w") as f:
        for n,p in sorted(all_points.items()):
            f.write(f"G {n} {p['lat']:.17g} {p['lon']:.17g}\n")
        for wid,w in sorted(ways.items()):
            if not any(n in stable and n in all_points for n in w["nodes"]):continue
            f.write(f"W {wid} {w['version']} {len(w['nodes'])}\n")
            for n in w["nodes"]:
                lat,lon=coordinates[n]
                gate=n if n in stable and n in all_points else 0
                f.write(f"{lat:.17g} {lon:.17g} {gate}\n")
    matches,near=defaultdict(list),defaultdict(set)
    for row in run_native(binary,graph,"geometry",request,output/"native-geometry.jsonl"):
        if row.pop("kind")=="near":
            near[row["node"]].add(row["edge"])
        else:
            n=row.pop("node")
            matches[n].append(row)
    for n,values in matches.items():
        unique={}
        for v in values:
            unique.setdefault((v["edge"],round(v["offsetMeters"],3)),v)
        matches[n]=list(unique.values())
    return matches,near


def topology_native(binary,graph,events,networks,covered,unknown,matches,output):
    request=output/"native-topology-input.txt"
    with request.open("w") as f:
        for edge,evs in sorted(events.items()):
            f.write("B "+str(edge)+" "+str(len(evs))+" "+" ".join(v[1] for v in sorted(evs))+"\n")
        for e in sorted(unknown):f.write(f"U {e}\n")
        for e in sorted(covered):f.write(f"C {e}\n")
        for e,values in sorted(networks.items()):
            for a,b,start,end,network in values:
                f.write(f"A {e} {a} {b} {start:.17g} {end:.17g} {network}\n")
        for node in sorted({v[k] for vs in matches.values() for v in vs for k in ("fromNode","toNode")}):
            f.write(f"Q {node}\n")
    labels,roots,closed,tainted,new={},{},{},{},[]
    for row in run_native(binary,graph,"topology",request,output/"native-topology.jsonl"):
        kind=row.pop("kind")
        if kind=="component":
            r=row["id"];labels[r]=set(row["states"]);tainted[r]=row["unknownBoundaries"]
            if row["closed"]:closed[r]=next(iter(labels[r]))
        elif kind=="root":roots[row["node"]]=row["root"]
        elif kind=="interior":new.append(row)
        elif kind=="summary":unknown_count=row["unknownBoundaryEdges"]
        else:raise ValueError("Unexpected native topology record")
    return labels,roots,closed,tainted,new,unknown_count


def compile_batch(graph_path,pbf,brisal_pdf,output,binary):
    output.mkdir(parents=True,exist_ok=True)
    lines=BINDINGS.read_text().splitlines()
    hashes={f:sha(graph_path/f) for f in FILES}
    require(hashes==dict(l[8:].split("=",1) for l in lines if l.startswith("# graph.")),"Wrong graph")
    require(sha(CENSUS)==SOURCE_SHA,"Retained collection census changed")
    retained={p["id"]:p for p in json.loads(CENSUS.read_text())["chargeCandidates"]}
    registry,groups,official=official_registry(brisal_pdf)
    events,networks=defaultdict(list),defaultdict(list)
    covered=set()
    for l in lines:
        c=l.split(";")
        if l.startswith("coverage;"):covered.add(int(c[1]))
        elif l.startswith("crossing;"):events[int(c[1])].append((float(c[4]),c[6],int(c[2]),int(c[3])))
        elif l.startswith("network;"):networks[int(c[1])].append((int(c[2]),int(c[3]),float(c[4]),float(c[5]),c[6]))
    known_nodes={}
    reviews=json.loads((CONFIG/"portugal-fixed-corridors.json").read_text())
    for name in ["portugal-a5-mainline.json",*[x["review"] for x in reviews["corridors"]]]:
        review=json.loads((CONFIG/name).read_text())
        for n,event in review.get("chargePoints",{}).items():
            known_nodes[int(n)]=event
    for evs in events.values():
        for _,event,_,_ in evs:
            role,_,identity=event.partition(":")
            if role in ("entry","exit") and identity in registry:
                registry[identity]["mappedRoles"].append(role)
    current,ways,coordinates=capture(pbf,retained)
    write(output/"collection-source.json",dict(source=OSM,sourceSha256=sha(pbf),
        attribution="OpenStreetMap contributors, ODbL",points=list(current.values()),
        ways=list(ways.values()),coordinates=coordinates))
    matches,near=geometry_candidates(binary,graph_path,retained,current,ways,coordinates,output)
    unknown=set()
    all_points={**current,**retained}
    for n in all_points:
        known=known_nodes.get(n)
        if known and any(known==ev[1] for v in matches.get(n,[]) for ev in events.get(v["edge"],[])):
            continue
        unknown.update(v["edge"] for v in matches.get(n,[]))
        unknown.update(near.get(n,()))
    labels,roots,closed,tainted,new,unknown_count=topology_native(
        binary,graph_path,events,networks,covered,unknown,matches,output)
    # Index every historic code, including open-system stations, so
    # grouped GPS collisions never silently select a ticket station.
    positions=defaultdict(set)
    for code,devices in groups.items():
        for d in devices:
            if d["coordinateHypothesis"]:positions[code].add(tuple(d["coordinateHypothesis"]))
    station_candidates=[]
    for n,p in all_points.items():
        if n in known_nodes:continue
        point=(p["lat"],p["lon"])
        distances=sorted((min(metres(point,q) for q in loc),code)
                         for code,loc in positions.items())
        nearby=[dict(stationId=code,meters=round(dist,1)) for dist,code in distances if dist<=750]
        if not nearby:continue
        witnesses=matches.get(n,[])
        row=dict(osmNode=n,coordinate=point,sourceTags=p["tags"],officialCandidates=nearby,
                 graphWitnesses=witnesses,nearEdges=sorted(near.get(n,())),
                 status="review_required")
        if len(nearby)==1 and len(witnesses)==1:
            code=nearby[0]["stationId"]
            identity="brisa-published:"+code
            if identity in registry:
                v=witnesses[0]
                left=labels.get(roots[v["fromNode"]],set())
                right=labels.get(roots[v["toNode"]],set())
                role="entry" if left=={"outside"} and right=={"brisa-published"} else (
                    "exit" if left=={"brisa-published"} and right=={"outside"} else None)
                if role and role in registry[identity]["requiredRoles"]:
                    row["proposedEvent"]=role+":"+identity
                registry[identity]["candidates"].append(row)
        else:
            for candidate in nearby:
                identity="brisa-published:"+candidate["stationId"]
                if identity in registry:registry[identity]["candidates"].append(row)
        station_candidates.append(row)
    # Candidate-only expansion: no unreviewed monetary event is inserted.
    # It is valid only for a fully enclosed component of already reviewed
    # ticket boundaries; outside components never become globally free.
    additions=["coverage;"+str(v["edge"])+";;;;;" for v in new]
    coverage=sorted(covered|{v["edge"] for v in new})
    payload="\n".join([l for l in lines if l.startswith("#")]+
        ["kind;edge;from;to;offsetMeters;edgeLengthMeters;chargeId"]+
        ["coverage;"+str(e)+";;;;;" for e in coverage]+
        [l for l in lines if l.startswith(("crossing;","network;"))]+
        ["network;{edge};{fromNode};{toNode};0.000000000;{lengthMeters:.1f};{network}".format(**v) for v in new])+"\n"
    (output/"mainland.topology-candidate.csv").write_text(payload)
    for r in registry.values():r["mappedRoles"]=sorted(set(r["mappedRoles"]))
    # Preserve *every* fare identity even where an official document has
    # missing coordinates or provides another operator's chainage only.
    summary=dict(status="candidate-only",graphDigests=hashes,sourceSha256=sha(pbf),
        official=official,stationIdentities=len(registry),
        identitiesWithOfficialDevices=sum(bool(r["devices"]) for r in registry.values()),
        identitiesWithGraphCandidates=sum(bool(r["candidates"]) for r in registry.values()),
        identitiesWithProposedRole=sum(any("proposedEvent" in c for c in r["candidates"]) for r in registry.values()),
        physicalCandidates=len(all_points),uniqueGraphWitnesses=sum(len(v)==1 for v in matches.values()),
        ambiguousGraphWitnesses=sum(len(v)>1 for v in matches.values()),
        unknownBoundaryEdges=unknown_count,conflictedComponents=sum(len(v)>1 for v in labels.values()),
        closedPaidComponents=len(closed),newInteriorEdges=len(new),
        newInteriorMeters=round(sum(v["lengthMeters"] for v in new),1),
        shippedBindingSha256=sha(BINDINGS),candidateBindingSha256=sha(output/"mainland.topology-candidate.csv"))
    write(output/"station-registry.json",list(registry.values()))
    write(output/"station-candidates.json",station_candidates)
    write(output/"topology-proof.json",dict(summary=summary,interiorEdges=new,
        components=[dict(id=r,states=sorted(v),closed=r in closed,
            unknownBoundaries=sorted(tainted.get(r,()))) for r,v in labels.items()]))
    write(output/"summary.json",summary)
    print("TICKET_TOPOLOGY="+json.dumps(summary,ensure_ascii=False),flush=True)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--graph",type=Path,required=True)
    p.add_argument("--binary",type=Path,required=True)
    p.add_argument("--output",type=Path,required=True)
    p.add_argument("--pbf",type=Path)
    p.add_argument("--brisal",type=Path)
    a=p.parse_args()
    a.output.mkdir(parents=True,exist_ok=True)
    if a.brisal is None:
        a.brisal=a.output/"brisal-ddie.pdf"
        download(BRISAL,a.brisal,5*1024*1024)
    if a.pbf is None:
        a.pbf=Path("/tmp/atlas-ticket-portugal.osm.pbf")
        checksum=Path("/tmp/atlas-ticket-portugal.md5")
        download(OSM+".md5",checksum,4096)
        expected=checksum.read_text().split()[0]
        require(bool(re.fullmatch("[a-f0-9]{32}",expected)),"Invalid PBF checksum")
        download(OSM,a.pbf,1500*1024*1024)
        with a.pbf.open("rb") as f:
            require(hashlib.file_digest(f,"md5").hexdigest()==expected,"PBF changed during capture")
    compile_batch(a.graph,a.pbf,a.brisal,a.output,a.binary)
