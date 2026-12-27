#!/usr/bin/env python3
"""Measure national identity coverage; proposals are never promoted to charges."""
import argparse
from collections import Counter, defaultdict
import csv
import hashlib
import json
from pathlib import Path
import re
import unicodedata

ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT / "tools/toll-binding-config"
ASSETS = ROOT / "android/native-app/src/main/assets"
CENSUS = CONFIG / "portugal-cascais-approaches.source.json"
SOURCE_SHA = "720c89ba17944888775d4da6ab9bbb88410fdeb03e0f11a1264b06ff0bc5585b"
HEADER = ROOT / "native/src/portugal_local_toll_policy.hpp"


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def table(path):
    return list(csv.DictReader((l for l in path.read_text().splitlines() if l and not l.startswith("#")), delimiter=";"))


def norm(name):
    name = unicodedata.normalize("NFKD", name.casefold())
    return "".join(c for c in name if c.isascii() and c.isalnum())


def audit(graph=None):
    if sha(CENSUS) != SOURCE_SHA:
        raise ValueError("Retained collection census changed")
    source = json.loads(CENSUS.read_text())
    points = source["chargeCandidates"]
    if len(points) != 735 or len({p["id"] for p in points}) != 735:
        raise ValueError("Incomplete national census")
    binding = ASSETS / "toll-bindings/Portugal/mainland.csv"
    lines = binding.read_text().splitlines()
    hashes = dict(l[8:].split("=", 1) for l in lines if l.startswith("# graph."))
    header = HEADER.read_text()
    coordinates = re.findall(r"^  \{(-?\d+\.\d+), (-?\d+\.\d+)\},$", header, re.M)
    if coordinates != [(f"{p['lat']:.7f}", f"{p['lon']:.7f}") for p in points]:
        raise ValueError("Native local-road policy lost or changed collection candidates")
    graph_header = dict(re.findall(r'\{"([^"]+\.bin)","([a-f0-9]{64})"\}', header))
    if len(hashes) != 7 or graph_header != hashes:
        raise ValueError("Local-road policy is not bound to the exact graph identity")
    if graph is not None and any(sha(graph / k) != v for k, v in hashes.items()):
        raise ValueError("Actual graph differs from census-bound policy")
    events = [l.split(";")[-1] for l in lines if l.startswith("crossing;")]
    event_set = set(events)
    fixed = {r["charge"]: r for r in table(ASSETS / "toll-charges/Portugal.csv")}
    fares_path = ASSETS / "toll-fares/Portugal.csv"
    fares = table(fares_path)
    stations = {(r["network"], r[field]) for r in fares for field in ("entry", "exit")}
    entries, exits = set(), set()
    for event in event_set:
        if event.startswith(("entry:", "exit:")):
            role, network, station = event.split(":")
            if (network, station) not in stations:
                raise ValueError("Mapped event has no published station: "+event)
            (entries if role == "entry" else exits).add((network, station))
        elif event not in fixed:
            raise ValueError("Mapped fixed event has no published fare: "+event)
    # Published through-ticket identifiers describe the observed local
    # crossing in a different matrix. Preserve direct counts separately.
    through_entries, through_exits = set(), set()
    gates = {line.split(";")[1]: line.split(";")[-1] for line in lines
             if line.startswith("crossing;")}
    for line in lines:
        if line.startswith("# throughStation."):
            source, target = line[len("# throughStation."):].split("=")
            roles = [role for role in ("entry", "exit") if role+":"+source in event_set]
        elif line.startswith("# throughLane."):
            lane, pair = line[len("# throughLane."):].split("=")
            source, target = pair.split(";")
            roles = [role for role in ("entry", "exit") if role+":"+source == gates.get(lane)]
        else:
            continue
        identity = tuple(target.split(":"))
        if not roles or identity not in stations or identity[0] == source.split(":")[0]:
            raise ValueError("Invalid through-ticket evidence: "+line)
        for role in roles:
            (through_entries if role == "entry" else through_exits).add(identity)
    direct = entries | exits
    aliases = (through_entries | through_exits) - direct
    # Only one endpoint may be translated on a through journey.
    def addressable_through(row):
        start, end = (row["network"], row["entry"]), (row["network"], row["exit"])
        return ((start in entries and end in through_exits) or
                (start in through_entries and end in exits)) and not (start in entries and end in exits)

    reviews = json.loads((CONFIG / "portugal-fixed-corridors.json").read_text())
    files = ["portugal-a5-mainline.json"] + [r["review"] for r in reviews["corridors"]]
    reviewed = {}
    for file in files:
        review = json.loads((CONFIG / file).read_text())
        for node, event in review.get("chargePoints", {}).items():
            node = int(node)
            if node in reviewed and reviewed[node] != event:
                raise ValueError("Conflicting reviewed collection identity")
            if event not in event_set:
                raise ValueError("Reviewed collection identity missing in shipped graph: "+event)
            reviewed[node] = event
    # Name matching is only a ranked review suggestion. Ambiguous names,
    # direction, inactive facilities and physical geometry still require evidence.
    names = defaultdict(set)
    for charge, row in fixed.items():
        names[norm(row["name"])].add(charge)
    for l in fares_path.read_text().splitlines():
        if l.startswith("# stationName."):
            key, name = l[len("# stationName."):].split("=", 1)
            network, station = key.rsplit(".", 1)
            names[norm(name)].add(network+":"+station)
    unmatched = []
    matched = []
    for p in points:
        if p["id"] in reviewed:
            matched.append(dict(osmNode=p["id"], event=reviewed[p["id"]]))
        else:
            tags = p.get("tags", {})
            name = tags.get("name", "")
            candidates = sorted(names.get(norm(name), ())) if name else []
            unmatched.append(dict(osmNode=p["id"], lat=p["lat"], lon=p["lon"], name=name,
                kind=tags.get("highway", tags.get("barrier", "")), operator=tags.get("operator", ""),
                proposedTariffIdentities=candidates, status="review_required"))
    addressable = sum((r["network"], r["entry"]) in entries and
                      (r["network"], r["exit"]) in exits for r in fares)
    return dict(scope="Mainland retained OSM candidates and published tariff identities; not active facilities or national route-price coverage",
        graphDigests=hashes, sourceSha256=SOURCE_SHA, bindingSha256=sha(binding),
        censusCandidates=len(points), matchedReviewedCandidates=len(matched),
        unresolvedCandidates=len(unmatched), mappedEvents=len(events),
        publishedFixedTariffs=len(fixed), mappedFixedTariffs=len(set(fixed)&event_set),
        missingFixedTariffs=sorted(set(fixed)-event_set),
        publishedStationIdentities=len(stations), mappedStationIdentities=len(entries|exits),
        throughOnlyIdentities=sorted(":".join(s) for s in aliases),
        missingIdentitiesAfterThrough=sorted(":".join(s) for s in stations-direct-aliases),
        additionalPairsWithOneThroughEndpoint=sum(map(addressable_through, fares)),
        missingEntryIdentities=sorted(":".join(s) for s in stations-entries),
        missingExitIdentities=sorted(":".join(s) for s in stations-exits),
        publishedDirectedFarePairs=len(fares), pairsWithBothDirectedEndpointsMapped=addressable,
        matched=matched, reviewQueue=unmatched)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--graph", type=Path)
    p.add_argument("--output", type=Path, required=True)
    args = p.parse_args()
    result = audit(args.graph)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2, ensure_ascii=False)+"\n")
    print(json.dumps({k:v for k,v in result.items() if k not in ("matched","reviewQueue","missingEntryIdentities","missingExitIdentities","missingIdentitiesAfterThrough")},ensure_ascii=False),flush=True)
