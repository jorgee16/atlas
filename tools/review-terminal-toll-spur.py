#!/usr/bin/env python3
"""Certify a specifically reviewed local terminal spur, not arbitrary untolled roads."""
import argparse
import hashlib
import importlib.util
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT / "tools/toll-binding-config"
spec = importlib.util.spec_from_file_location("edge_audit", ROOT / "tools/inspect-toll-edge.py")
audit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audit)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def distance(a, b):
    p, q = map(math.radians, (a[0], b[0]))
    x = math.sin((q-p)/2)**2 + math.cos(p)*math.cos(q)*math.sin(math.radians(b[1]-a[1])/2)**2
    return 12742000*math.asin(math.sqrt(min(1, max(0, x))))


def require(condition, message):
    if not condition:
        raise ValueError(message)


def validate(review, source, report):
    require(review["schemaVersion"] == 1 and review["country"] == "Portugal"
            and review["reviewed"] is True and review["kind"] == "reviewed-terminal-spur"
            and review["sourceStreet"].startswith("https://") and review["sourceStreetEvidence"]
            and review["tariffSource"].startswith("https://"), "Missing independent local road review")
    require(report["graphDigests"]["edges.bin"] == review["graphEdgesSha256"], "Wrong graph identity")
    target = report["target"]
    neighborhood = {v["edge"]: v for v in [target, *report["neighbors"]]}
    pair = set(review["edges"])
    leaf, anchor = review["leafNode"], review["anchorNode"]
    require(len(pair) == 2 and target["edge"] in pair and pair <= neighborhood.keys(), "Missing directed pair")
    a, b = [neighborhood[index] for index in sorted(pair)]
    require({(a["fromNode"], a["toNode"]), (b["fromNode"], b["toNode"])} ==
            {(leaf, anchor), (anchor, leaf)}, "Not a reciprocal terminal connection")
    require(a["polyline"] == list(reversed(b["polyline"])), "Different reverse geometry")
    require(all(v["name"] == review["name"] and v["drive"] and v["roadFlags"] == 0
                and not v["tollFlag"] and not v["ref"] and not v["events"]
                and v["meters"] == review["lengthMeters"] for v in (a, b)), "Unexpected road or toll evidence")
    require(0 < review["lengthMeters"] <= 100, "Not a short terminal spur")
    require({v["edge"] for v in neighborhood.values() if v["drive"] and
             leaf in (v["fromNode"], v["toNode"])} == pair, "Leaf has another drivable connection")
    adjacent = [v for v in neighborhood.values() if v["drive"] and v["edge"] not in pair]
    require(bool(adjacent) and all(v["covered"] and not v["events"] and not v["tollFlag"]
            and v["name"] == review["anchorRoad"] and anchor in (v["fromNode"], v["toNode"])
            for v in adjacent), "Anchor has unreviewed or charged approaches")
    require(source["country"] == review["country"] and len(source["chargeCandidates"]) == 735
            and source["nationalChargeCensusOsmSha256"] ==
            "df78e471f656ddb4738c5b298d59c3ec0d9408bee25d12fc239d7d5e88232147",
            "Wrong retained nationwide collection census")
    # Triangle inequality: every point of the short spur is within its
    # path length of the endpoint. This lower bound is intentionally conservative.
    clearance = min(distance(a["polyline"][0], (p["lat"],p["lon"]))
                    for p in source["chargeCandidates"]) - a["meters"]
    require(review["minimumChargeClearanceMeters"] >= 200
            and clearance > review["minimumChargeClearanceMeters"], "Nearby collection candidate")
    return dict(edges=sorted(pair), anchorEdges=sorted(v["edge"] for v in adjacent),
                conservativeChargeClearanceMeters=clearance, road=review["name"],
                scope=review["scope"])


def generate(graph, review_path, source_path, seed_path, already_shipped=False):
    review = json.loads(review_path.read_text())
    require(source_path.name == review["chargeCensusSource"] and
            digest(source_path) == review["chargeCensusSourceSha256"], "Census source hash mismatch")
    report = audit.inspect(graph, review["edges"][0], seed_path)
    witness = validate(review, json.loads(source_path.read_text()), report)
    lines = seed_path.read_text().splitlines()
    covered = {int(line.split(";")[1]) for line in lines if line.startswith("coverage;")}
    pair = set(witness["edges"])
    tag = "# reviewedTerminalSpur." + review_path.stem + "=" + digest(source_path)
    comments = [line for line in lines if line.startswith("#")]
    if already_shipped:
        require(pair <= covered and tag in comments, "Reviewed terminal spur missing from shipped bindings")
        text = seed_path.read_text()
    else:
        require(not pair & covered and tag not in comments, "Overlapping terminal spur evidence")
        tail = [line for line in lines if line.startswith(("crossing;", "network;"))]
        text = "\n".join(comments + [tag, "kind;edge;from;to;offsetMeters;edgeLengthMeters;chargeId"]
                         + ["coverage;"+str(i)+";;;;;" for i in sorted(covered | pair)] + tail) + "\n"
    return text, dict(country=review["country"], scope=review["scope"],
        reviewSha256=digest(review_path), sourceSha256=digest(source_path), seedSha256=digest(seed_path),
        graphDigests=report["graphDigests"], seedCoveredEdges=len(covered),
        additionalCoveredEdges=len(pair), bindingsSha256=hashlib.sha256(text.encode()).hexdigest(),
        witness=witness)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--graph", type=Path, required=True)
    p.add_argument("--review", type=Path, default=CONFIG/"portugal-elvas-terminal-review.json")
    p.add_argument("--source", type=Path, default=CONFIG/"portugal-cascais-approaches.source.json")
    p.add_argument("--bindings", type=Path, default=ROOT/"android/native-app/src/main/assets/toll-bindings/Portugal/mainland.csv")
    p.add_argument("--report", type=Path, required=True)
    a = p.parse_args()
    _, report = generate(a.graph, a.review, a.source, a.bindings, already_shipped=True)
    a.report.parent.mkdir(parents=True, exist_ok=True)
    a.report.write_text(json.dumps(report, indent=2, ensure_ascii=False)+"\n")
    print(json.dumps(report, ensure_ascii=False), flush=True)
