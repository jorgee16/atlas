#!/usr/bin/env python3
"""Locate retained physical collection candidates on exact graph vertices.

Reports only; no nearest-road snapping, tariff inference, or mutation.
A matching coordinate is not a sufficient source/direction/identity witness
for certifying a price. The result is a worklist for directed review.
"""
import argparse
import bisect
from collections import defaultdict, Counter
from contextlib import ExitStack
import hashlib
import json
import mmap
from pathlib import Path
import struct

ROOT=Path(__file__).resolve().parents[1]
CONFIG=ROOT/"tools/toll-binding-config"
ASSETS=ROOT/"android/native-app/src/main/assets"
FILES=("nodes.bin","edges.bin","geometry.bin","roads.bin","strings.bin","restrictions.bin","spatial-index.bin")
SOURCE_SHA="720c89ba17944888775d4da6ab9bbb88410fdeb03e0f11a1264b06ff0bc5585b"


def sha(path):
    with path.open("rb") as f:return hashlib.file_digest(f,"sha256").hexdigest()


def key(lat,lon):
    return struct.pack("<ff",lat,lon)


def endpoint_matches(node_candidates,source,target,arc_candidates,reverse,arc_count):
    # A gate at a split belongs to outgoing edge, not its incoming edge.
    # Retain incoming endpoint evidence for review, but no double event.
    result=[]
    for node in node_candidates.get(source,()):
        result.append((node,"start",None))
    for node,position in arc_candidates:
        index=arc_count-1-position if reverse else position
        if node in node_candidates.get(source,()) or node in node_candidates.get(target,()):continue
        result.append((node,"interior",index))
    for node in node_candidates.get(target,()):
        result.append((node,"end",None))
    return result


def audit(graph):
    source=CONFIG/"portugal-cascais-approaches.source.json"
    if sha(source)!=SOURCE_SHA:raise ValueError("Retained census changed")
    points=json.loads(source.read_text())["chargeCandidates"]
    if len(points)!=735 or len({p["id"] for p in points})!=735:raise ValueError("Incomplete census")
    coords=defaultdict(list)
    for p in points:coords[key(p["lat"],p["lon"])].append(p["id"])
    binding=ASSETS/"toll-bindings/Portugal/mainland.csv"
    lines=binding.read_text().splitlines()
    expected=dict(l[8:].split("=",1) for l in lines if l.startswith("# graph."))
    actual={f:sha(graph/f) for f in FILES}
    if expected!=actual:raise ValueError("Actual graph differs from shipped binding")
    evidence=defaultdict(list)
    for l in lines:
        if l.startswith(("coverage;","crossing;","network;")):
            row=l.split(";");evidence[int(row[1])].append(row)
    u32=lambda b,o:struct.unpack_from("<I",b,o)[0]
    matches=defaultdict(list)
    with ExitStack() as stack:
        n,e,g,r,s=[stack.enter_context(mmap.mmap(stack.enter_context((graph/f).open("rb")).fileno(),
            0,access=mmap.ACCESS_READ)) for f in FILES[:5]]
        for buf,magic in zip((n,e,g,r,s),(b"RNOD",b"REDG",b"RGEO",b"RROD",b"RSTR")):
            if buf[:4]!=magic or u32(buf,4)!=6:raise ValueError("Unsupported graph format")
        node_count,edge_count,arc_count=u32(n,8),u32(e,12),u32(g,8)
        node_candidates={}
        for i in range(node_count):
            hit=coords.get(n[16+i*12:24+i*12])
            if hit:node_candidates[i]=hit
        points_base=24+arc_count*8
        geometry_candidates={}
        for i in range(u32(g,12)):
            hit=coords.get(g[points_base+i*8:points_base+i*8+8])
            if hit:geometry_candidates[i]=hit
        indices=sorted(geometry_candidates)
        arcs={}
        for i in range(arc_count):
            off,count=struct.unpack_from("<II",g,24+i*8)
            start=bisect.bisect_left(indices,off)
            end=bisect.bisect_left(indices,off+count)
            if start!=end:
                arcs[i]=(count,[(node,j-off) for j in indices[start:end] for node in geometry_candidates[j]])
        base=20+(node_count+1)*4
        def string(offset):
            at=12+offset
            end=s.find(b"\0",at)
            if end<at:raise ValueError("Invalid graph road string")
            return s[at:end].decode("utf-8")
        for src in range(node_count):
            start,end=struct.unpack_from("<II",e,20+src*4)
            for i in range(start,end):
                target,dm,attrs,geom,road=struct.unpack_from("<IIIII",e,base+i*20)
                if not geom&0x20000000:continue
                arc=geom&0x1fffffff
                if src not in node_candidates and target not in node_candidates and arc not in arcs:continue
                count,hits=arcs.get(arc,(0,[]))
                observations=endpoint_matches(node_candidates,src,target,hits,bool(geom&0x80000000),count)
                if not observations:continue
                at=16+road*36
                meta=dict(edge=i,fromNode=src,toNode=target,meters=dm/10,roadClass=(attrs>>24)&0x7f,
                    roadFlags=u32(r,at+32),ref=string(u32(r,at+4)),name=string(u32(r,at)),
                    destination=string(u32(r,at+8)),coverage=evidence.get(i,[]))
                for node,position,geometry_index in observations:
                    matches[node].append(dict(meta,position=position,geometryIndex=geometry_index))
    a41=json.loads((CONFIG/"portugal-a41-device-candidates.json").read_text())
    target={n:st["number"] for st in a41["stations"] for n in st["nodes"]}
    records=[]
    for p in points:
        options=matches.get(p["id"],[])
        directed=[v for v in options if v["position"]!="end"]
        records.append(dict(osmNode=p["id"],lat=p["lat"],lon=p["lon"],tags=p["tags"],
            exactCoordinateCollision=len(coords[key(p["lat"],p["lon"])])>1,
            candidateA41Facility=target.get(p["id"]),directedOptions=len(directed),options=options,
            status="review-required" if options else "no-exact-vertex"))
    counts=Counter(r["status"] for r in records)
    return dict(scope="Exact retained OSM coordinates on distributed mainland graph vertices only; no tariff certified",
        graphDigests=actual,censusSha256=SOURCE_SHA,counts=dict(counts),total=len(records),
        a41=[r for r in records if r["candidateA41Facility"] is not None],records=records)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--graph",type=Path,required=True);p.add_argument("--output",type=Path,required=True)
    a=p.parse_args();report=audit(a.graph)
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps(report,indent=2,ensure_ascii=False)+"\n")
    print(json.dumps({k:v for k,v in report.items() if k not in ("records","a41")},ensure_ascii=False),flush=True)
    print("A41_EXACT_VERTEX_EVIDENCE="+json.dumps(report["a41"],ensure_ascii=False),flush=True)
