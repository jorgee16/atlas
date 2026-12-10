#!/usr/bin/env python3
"""Run every Android price fixture through the real native graph before JNI/UI.

This supplements, never substitutes for, Android instrumentation. Monetary
expectations remain in the reviewed fixtures; incomplete prices must still fail
closed. Four read-only workers share the OS graph cache without altering it.
"""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
GRAPH_FILES = ('nodes.bin', 'edges.bin', 'geometry.bin', 'roads.bin', 'strings.bin',
               'restrictions.bin', 'spatial-index.bin')
NAV_FIELDS = ('points', 'edgeIndexes', 'maneuvers', 'distanceMeters', 'durationSeconds',
              'visualProtectedPoints')


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def check_case(case):
    before, after = case['before'], case['after']
    for field in NAV_FIELDS:
        if before.get(field) != after.get(field):
            raise ValueError(f"Pricing changed {case['id']}: {field}")
    pricing, amount = after['tollPricing'], after['tollAmount']
    expected = case['expectedPricing']
    if expected == 'exact':
        if not case['applied'] or pricing != 'exact' or amount != case['expectedAmount']:
            raise ValueError('Incorrect confirmed total: ' + case['id'])
        if case['id'].startswith('a41-'):
            parts = case['id'].split('-')
            stations = ([int(parts[2])] if parts[1] == 'gate' else
                        list(range(3, 10) if parts[2] == 'east' else range(9, 2, -1)))
            charges = [row['chargeId'] for row in after['tollRoads']]
            if charges != [f'ascendi:grande-porto:{station:02d}' for station in stations]:
                raise ValueError('Wrong A41 facilities or encounter order: ' + case['id'])
            if after['tollFreeVerified'] != (case['expectedAmount'] == 0):
                raise ValueError('Wrong A41 class exemption: ' + case['id'])
        elif case['id'].startswith('a1-network-0118-') and case['id'].split('-')[3] in {'0134','0112','0113','0114','0115','0116','0117'}:
            destination = case['id'].split('-')[3]
            charges = [row['chargeId'] for row in after['tollRoads']]
            if charges != ['brisa-published:0118:0119', f'brisa-published:0119:{destination}']:
                raise ValueError('Incorrect two-journey Coimbra toll sequence: ' + case['id'])
        elif case['id'].startswith('a5-oeiras-ii-'):
            free = case['expectedAmount'] == 0
            if (after['tollFreeVerified'] != free or
                [row['chargeId'] for row in after['tollRoads']] != ([] if free else ['brisa:0505'])):
                raise ValueError('Incorrect Oeiras II crossing: ' + case['id'])
    elif expected == 'none':
        if pricing != 'none' or amount != 0 or after['hasTolls'] or not after['tollFreeVerified']:
            raise ValueError('Incorrect certified free traversal: ' + case['id'])
    else:
        if case['applied'] or pricing == 'exact' or after['tollFreeVerified']:
            raise ValueError('Unreviewed traversal certified: ' + case['id'])
        if expected == 'incomplete' and after['tollPricingReason'] != 'unreviewed_edge':
            raise ValueError('Incomplete-coverage refusal changed: ' + case['id'])
        if expected == 'unavailable' and (pricing != 'unavailable' or amount is not None):
            raise ValueError('Unavailable price was replaced: ' + case['id'])
    if after['hasTolls'] and pricing != 'exact' and amount == 0:
        raise ValueError('Unknown charge represented as zero: ' + case['id'])
    return ('verifiedFree' if after['tollFreeVerified'] else
            'confirmed' if pricing == 'exact' else
            'estimated' if pricing == 'estimate' and amount is not None else 'unavailable')


def audit(binary, graph, output, workers=4):
    assets = ROOT / 'android/native-app/src/main/assets'
    fixture_dir = ROOT / 'android/native-app/src/androidTest/assets/tolls'
    bindings = assets / 'toll-bindings/Portugal/mainland.csv'
    metadata = dict(line[1:].strip().split('=', 1) for line in bindings.read_text().splitlines()
                    if line.startswith('#') and '=' in line)
    hashes = {name: sha(graph / name) for name in GRAPH_FILES}
    if any(metadata.get('graph.' + name) != value for name, value in hashes.items()):
        raise ValueError('Installed graph differs from the reviewed proof')
    fixtures = sorted(fixture_dir.glob('*cases.csv'))
    rows = [r for f in fixtures for r in csv.DictReader(f.open(), delimiter=';')]
    if len(rows) < 560 or len({r['id'] for r in rows}) != len(rows):
        raise ValueError('Missing or duplicate original route fixtures')
    output.mkdir(parents=True, exist_ok=True)
    (output / 'actual-graph-digests.csv').write_text(''.join(f'{k};{v}\n' for k, v in hashes.items()))
    with tempfile.TemporaryDirectory() as tmp:
        def run(index):
            path = Path(tmp) / f'{index}.csv'
            with path.open('w') as stream:
                writer = csv.DictWriter(stream, fieldnames=list(rows[0]), delimiter=';')
                writer.writeheader()
                writer.writerows(rows[index::workers])
            command = [str(binary.resolve()), str(graph.resolve()), 'Portugal',
                       str(assets / 'tolls/Portugal.csv'), str(assets / 'toll-charges/Portugal.csv'),
                       str(bindings), str((output / 'actual-graph-digests.csv').resolve()), str(path),
                       str(assets / 'toll-fares/Portugal.csv')]
            return json.loads(subprocess.check_output(command, text=True, timeout=600))
        with ThreadPoolExecutor(max_workers=workers) as pool:
            cases = [case for result in pool.map(run, range(workers)) for case in result]
    by_id = {c['id']: c for c in cases}
    if len(cases) != len(rows) or set(by_id) != {r['id'] for r in rows}:
        raise ValueError('Native CLI omitted or duplicated a route')
    counts = Counter()
    summaries = []
    for row in rows:
        case = by_id[row['id']]
        status = check_case(case)
        after = case['after']
        if after['tollVehicleClass'] != int(row['class']):
            raise ValueError('Vehicle class changed: ' + row['id'])
        counts[status] += 1
        navhash = hashlib.sha256(json.dumps({k: after.get(k) for k in NAV_FIELDS},
                                           sort_keys=True, separators=(',', ':')).encode()).hexdigest()
        summaries.append(dict(id=case['id'], status=status, amount=after['tollAmount'],
                              reason=after['tollPricingReason'], vehicleClass=after['tollVehicleClass'],
                              navigationSha256=navhash,
                              firstBlockingEdge=after.get('firstUnreviewedTollEdge'),
                              unreviewedEdges=after.get('tollUnreviewedEdges')))
    report = dict(scope='Actual native graph; all original Android price fixtures retained. Not JNI, UI or driving evidence.',
                  graphDigests=hashes, bindingsSha256=sha(bindings),
                  catalogs={kind: sha(assets / kind / 'Portugal.csv') for kind in ('tolls', 'toll-charges', 'toll-fares')},
                  fixtures={f.name: sha(f) for f in fixtures}, total=len(cases), counts=dict(counts),
                  navigationUnchangedByPricing=True, cases=summaries)
    (output / 'native-quotes.json').write_text(json.dumps([by_id[r['id']] for r in rows]) + '\n')
    (output / 'summary.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, required=True)
    parser.add_argument('--graph', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--workers', type=int, choices=range(1, 5), default=4)
    args = parser.parse_args()
    report = audit(args.binary, args.graph, args.output, args.workers)
    print(json.dumps({k: report[k] for k in ('total', 'counts', 'navigationUnchangedByPricing')}))
