"""Recheck the reviewed directed links against the pinned mainland graph and toll census."""
import argparse
import json
import runpy
import tempfile
from pathlib import Path

from toll_free_geometry import _distance, _project

TOOLS = Path(__file__).resolve().parent
inspect = runpy.run_path(str(TOOLS / 'inspect-toll-edge.py'))['inspect']
routes = runpy.run_path(str(TOOLS / 'verify-national-toll-random.py'))
ASSETS = routes['ASSETS']


def audit_links(graph, binding):
    # The reviewed lists in the SHA-pinned Android asset are independent of
    # the test cases. Never generate coverage from a route or an expected price.
    inside, outside = set(), set()
    group = None
    for line in binding.read_text().splitlines():
        if line.startswith('# A1-A9, A10-A13'):
            group = inside
        elif line.startswith('# Cascais, Estoril, A5-A9'):
            group = outside
        elif line.startswith('#'):
            group = None
        elif group is not None and line.startswith('coverage;'):
            group.add(int(line.split(';')[1]))
    if (len(inside), len(outside)) != (249, 301) or inside & outside:
        raise ValueError('Reviewed link set changed')
    census = TOOLS / 'toll-binding-config/portugal-cascais-approaches.source.json'
    if routes['sha'](census) != '720c89ba17944888775d4da6ab9bbb88410fdeb03e0f11a1264b06ff0bc5585b':
        raise ValueError('Changed collection census')
    points = [(p['lat'], p['lon']) for p in json.loads(census.read_text())['chargeCandidates']]
    links = inspect(graph, min(inside), binding, batch=inside | outside)
    # Only these specific approaches have a motorway toll flag without a
    # charge. They are outside the plazas, or the A5 to A9 interchange.
    approaches = {23416, 4144819, 4144820, 175206, 76006, 28781, 28783, 2804206}
    nearest = {}
    for idx, edge in links.items():
        if not edge['drive'] or not edge['covered']:
            raise ValueError(f'Invalid drive access {idx}')
        if idx in inside:
            if len(edge['events']) != 1:
                raise ValueError(f'Missing or ambiguous span {idx}')
            kind, _, start, end, lo, hi, net = edge['events'][0]
            if (kind, int(start), int(end), float(lo), float(hi), net) != (
                    'network', edge['fromNode'], edge['toNode'], 0., edge['meters'], 'brisa-published'):
                raise ValueError(f'Wrong network interval {idx}')
        elif edge['events'] or edge['tollFlag'] != (idx in approaches):
            raise ValueError(f'Unexpected collection or flag {idx}')
        origin = edge['polyline'][0]
        shape = _project(edge['polyline'], origin)
        # Compare every polyline segment, including the interior of long arcs.
        nearest[idx] = min(_distance(p, shape) for p in _project(points, origin))
        if nearest[idx] <= 35:
            raise ValueError(f'Possible intervening collection {idx}')
    return dict(ticketLinks=len(inside), accessLinks=len(outside),
                minimumCensusDistanceMeters=min(nearest.values()))


def check_trips(graph, binary, binding):
    a, b = (38.6979, -9.4215), (40.2111, -8.4291)
    cases, expected = [], {}
    for start, end, entry, exit_ in [(a, b, '0911', '0118'), (b, a, '0118', '0911')]:
        for cls, total in enumerate([21.60, 38.05, 48.15, 53.20], 1):
            ident = f'{entry}-{exit_}-class-{cls}'
            charges = ['brisa:0501', f'brisa-published:{entry}:{exit_}']
            expected[ident] = charges if start == a else charges[::-1]
            cases.append([ident, *start, *end, cls, 'exact', total])
    fixed = {r['charge']: r for r in routes['rows'](ASSETS/'toll-charges/Portugal.csv')}
    fares = {(r['network'], r['entry'], r['exit']): r for r in routes['rows'](ASSETS/'toll-fares/Portugal.csv')}
    with tempfile.TemporaryDirectory() as temp:
        digests = Path(temp)/'graph.csv'
        digests.write_text(''.join(f"{n};{routes['sha'](graph/n)}\n" for n in routes['FILES']))
        # Require explicit reviewed coverage even with automatic local inference off.
        result = routes['quote'](binary, graph, binding, digests, cases, True)
    totals = {}
    for ident, *_, cls, pricing, total in cases:
        row = result[ident]
        quote = row['after']
        routes['verify_published'](quote, fixed, fares)
        if (quote['tollPricing'] != pricing or quote['tollAmount'] != total or
                quote['tollVehicleClass'] != cls or quote['tollUnreviewedEdges'] or
                [c['chargeId'] for c in quote['tollRoads']] != expected[ident] or
                any(quote[k] != row['before'][k] for k in routes['FIELDS'])):
            raise ValueError(f'Access, class, crossing order, price or navigation changed for {ident}')
        totals[ident] = total
    return totals


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('graph', 'binary', 'output'):
        parser.add_argument('--'+name, type=Path, required=True)
    args = parser.parse_args()
    binding = ASSETS/'toll-bindings/Portugal/mainland.csv'
    report = audit_links(args.graph, binding)
    report['classTotalsEUR'] = check_trips(args.graph, args.binary, binding)
    args.output.write_text(json.dumps(report, indent=2)+'\n')
    print(report)
