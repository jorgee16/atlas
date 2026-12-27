#!/usr/bin/env python3
"""Read the SHA-verified graph; report evidence gaps without certifying any edge."""
import argparse
import bisect
import hashlib
import json
import mmap
import struct
from contextlib import ExitStack
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FILES = ("nodes.bin", "edges.bin", "geometry.bin", "roads.bin", "strings.bin",
         "restrictions.bin", "spatial-index.bin")


def inspect(directory, edge_id, binding_path, *, batch=None):
    lines = binding_path.read_text().splitlines()
    metadata = dict(line[2:].split("=", 1) for line in lines if line.startswith("# ") and "=" in line)
    for name in FILES:
        with (directory / name).open("rb") as stream:
            actual = hashlib.file_digest(stream, "sha256").hexdigest()
        if actual != metadata.get("graph." + name):
            raise ValueError(f"Graph identity mismatch: {name}")
    rows = {}
    for line in lines:
        if line.startswith(("coverage;", "crossing;", "network;")):
            fields = line.split(";")
            rows.setdefault(int(fields[1]), []).append(fields)
    with ExitStack() as stack:
        n, e, g, r, s = [stack.enter_context(mmap.mmap(
            stack.enter_context((directory / name).open("rb")).fileno(),
            0, access=mmap.ACCESS_READ)) for name in FILES[:5]]
        u32 = lambda b, o: struct.unpack_from("<I", b, o)[0]
        for data, magic in zip((n, e, g, r, s), (b"RNOD", b"REDG", b"RGEO", b"RROD", b"RSTR")):
            if data[:4] != magic or u32(data, 4) != 6:
                raise ValueError("Unsupported graph format")
        nodes, count = u32(e, 8), u32(e, 12)
        if not 0 <= edge_id < count:
            raise ValueError("Invalid edge")
        offsets = memoryview(e)[20:20+(nodes+1)*4].cast("I")
        try:
            base = 20 + (nodes+1)*4
            points_base = 24 + u32(g, 8)*8

            def point(node):
                return struct.unpack_from("<ff", n, 16+node*12)

            def string(offset):
                end = s.find(b"\0", 12+offset)
                if end < 0:
                    raise ValueError("Invalid string")
                return s[12+offset:end].decode("utf-8")

            def describe(index):
                source = bisect.bisect_right(offsets, index)-1
                target, dm, attrs, geom, road = struct.unpack_from("<IIIII", e, base+index*20)
                off, size = struct.unpack_from("<II", g, 24+(geom&0x1fffffff)*8)
                shape = [struct.unpack_from("<ff", g, points_base+(off+i)*8) for i in range(size)]
                if geom&0x80000000:
                    shape.reverse()
                shape = [point(source)] + shape + [point(target)]
                at = 16+road*36
                evidence = rows.get(index, [])
                return dict(edge=index, fromNode=source, toNode=target, meters=dm/10,
                            name=string(u32(r, at)), ref=string(u32(r, at+4)),
                            destination=string(u32(r, at+8)), roadFlags=u32(r, at+32),
                            tollFlag=bool(u32(r, at+32)&4), drive=bool(geom&0x20000000),
                            roadIndex=road, covered=any(x[0]=="coverage" for x in evidence),
                            events=[x for x in evidence if x[0]!="coverage"],
                            polyline=shape)

            if batch is not None:
                if not batch or any(not 0 <= i < count for i in batch):
                    raise ValueError("Invalid batch")
                return {i: describe(i) for i in batch}
            target = describe(edge_id)
            adjacent_nodes = {target["fromNode"], target["toNode"]}
            neighbors = {i for node in adjacent_nodes for i in range(offsets[node], offsets[node+1])}
            for i in range(count):
                if u32(e, base+i*20) in adjacent_nodes:
                    neighbors.add(i)
            neighbors.discard(edge_id)
            return dict(scope="Read-only graph evidence; no free or charged certification",
                        graphDigests={name:metadata["graph."+name] for name in FILES},
                        target=target, neighbors=[describe(i) for i in sorted(neighbors)])
        finally:
            offsets.release()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--graph", type=Path, required=True)
    parser.add_argument("--edge", type=int, required=True)
    parser.add_argument("--bindings", type=Path, default=ROOT/"android/native-app/src/main/assets/toll-bindings/Portugal/mainland.csv")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    report = inspect(args.graph, args.edge, args.bindings)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2, ensure_ascii=False)+"\n")
    print(json.dumps(report, ensure_ascii=False), flush=True)
