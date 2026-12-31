"""Reproduce the supplemental exclusion points from the pinned IMT inventory."""
import hashlib
import json
import sys
from pathlib import Path

SOURCE = "bd292b2468ccbf25b9d3f07fef053ef1c79c82fea8494edd901e5627e8e274c7"


def generate(source):
    raw = source.read_bytes()
    if hashlib.sha256(raw).hexdigest() != SOURCE:
        raise ValueError("Review any change in the DDIE inventory before use")
    rows = json.loads(raw)
    points = sorted({tuple(r["coordinate"]) for r in rows if r.get("coordinate")})
    if len(rows) != 1229 or len(points) != 179:
        raise ValueError("Incomplete DDIE inventory")
    print("""#pragma once
#include "atlas/core.hpp"
#include <array>

namespace atlas::portugal_local_policy {
// IMT DDIE inventory, run 50139510863, Atlas-ticket-station-topology.
// Regenerate with tools/generate-pt-device-exclusions.py followed by
// station-recovery/official-ddie-inventory.json as the single argument.
// Includes historical devices. Never use these points to infer a charge.
inline constexpr std::array<Point,179> deviceExclusions={{""")
    for lat, lon in points:
        if not (36 < lat < 43 and -10 < lon < -6):
            raise ValueError("Unexpected device location")
        print(f"  {{{lat:.8f}, {lon:.8f}}},")
    print("}};\n} // namespace atlas::portugal_local_policy")


if __name__ == "__main__":
    generate(Path(sys.argv[1]))
