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
        elif line.startswith('# A9 south to A16 west'):
            group = outside
        elif line.startswith('#'):
            group = None
        elif group is not None and line.startswith('coverage;'):
            group.add(int(line.split(';')[1]))
    if (len(inside), len(outside)) != (249, 306) or inside & outside:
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


def supplemental_pairs(graph, binary, binding):
    """Probe reviewed alternative lanes and local A9 tickets once per directed pair."""
    import subprocess
    from decimal import Decimal
    from ticket_connections import rows, corridor, plan, published_plan, check_quotes

    config = TOOLS/'toll-binding-config'
    tariff = ASSETS/'toll-fares/Portugal.csv'
    published = plan(json.loads((config/'portugal-a9-section-fares.json').read_text()), binding, tariff)
    direct = published_plan(published['publishedNetwork'], binding, tariff)
    local = published_plan('pt-a9-linear', binding, tariff)
    expectations = {(a['publishedNetwork'], *p['id'].split('-')[:2]): p['expected']
                    for a in (direct, published, local) for p in a['probes']}
    gates = {edge: (start, end, event) for kind, edge, start, end, _, _, event in rows(binding)
             if kind == 'crossing'}
    prices = {(net, a, b): [int(Decimal(v)*100) for v in charges]
              for net, a, b, *charges in rows(tariff)}
    fixed = 'ascendi:grande-lisboa:01'
    access = next(r for r in routes['rows'](ASSETS/'toll-charges/Portugal.csv') if r['charge'] == fixed)
    supplement = [int(Decimal(access[f'class{c}'])*100) for c in range(1, 5)]
    tests, probes, expected, pairs = [], {}, {}, set()
    for net, a, b, first, last in rows(config/'portugal-supplemental-lanes.csv'):
        ident = '-'.join([a, b, first, last])
        pair = (net, a, b)
        if pair in pairs or ident in probes:
            raise ValueError(f'Duplicate supplemental pair {pair}')
        pairs.add(pair)
        events = expectations[pair]
        # The A16 interface requires one additional directed fixed crossing.
        # Start before it or finish after it, never on a virtual ticket edge.
        sequence = ([fixed] if a == 'a16' else []) + events + ([fixed] if b == 'a16' else [])
        if (gates[first][2], gates[last][2]) != (sequence[0], sequence[-1]):
            raise ValueError(f'Incorrect selected gates {ident}')
        tests.append(';'.join([ident, gates[first][0], gates[last][1]]))
        probes[ident] = dict(expected=events)
        expected[ident] = (pair, sequence)
    with tempfile.TemporaryDirectory() as temp:
        cases, hashes = Path(temp)/'cases', Path(temp)/'digests'
        cases.write_text('id;start;goal\n'+'\n'.join(tests)+'\n')
        hashes.write_text(''.join(f"{n};{routes['sha'](graph/n)}\n" for n in routes['FILES']))
        results = json.loads(subprocess.check_output([binary, graph, 'Portugal',
            ASSETS/'tolls/Portugal.csv', ASSETS/'toll-charges/Portugal.csv', binding,
            hashes, cases, tariff, '--ticket-probe']))
    if len(results) != len(probes) or {r['id'] for r in results} != set(probes):
        raise ValueError('Missing or duplicate supplemental result')
    checked = []
    for result in results:
        ident = result['id']
        pair, sequence = expected[ident]
        if result.get('events') != sequence or result['gaps'] or not result['accessComplete']:
            raise ValueError(f'Missing access, unexpected event or gap {ident}')
        amounts = prices[pair]
        if fixed in sequence:
            amounts = [v + extra for v, extra in zip(amounts, supplement)]
        if amounts != result['classCents']:
            raise ValueError(f'Incorrect four-class total {ident}')
        # Check continuity between the two ticket events after checking the
        # complete event sequence, retaining actual lane offsets and all edges.
        checked.append(dict(result, events=probes[ident]['expected']))
    corridor(binding, probes, checked)
    if not all(r['continuous'] for r in checked):
        raise ValueError('Discontinuous supplemental ticket')
    check_quotes(published, tariff, [r for r in checked
                 if expected[r['id']][0][0] == published['publishedNetwork']])
    if sum(net == 'pt-a9-linear' for net, a, b in pairs) != 54:
        raise ValueError('Missing A9 pair')
    return [dict(network=expected[r['id']][0][0], id=r['id'], events=r['events'],
                 classCents=r['classCents']) for r in results]


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('graph', 'binary', 'output'):
        parser.add_argument('--'+name, type=Path, required=True)
    args = parser.parse_args()
    binding = ASSETS/'toll-bindings/Portugal/mainland.csv'
    report = audit_links(args.graph, binding)
    report['classTotalsEUR'] = check_trips(args.graph, args.binary, binding)
    report['supplementalPairs'] = supplemental_pairs(args.graph, args.binary, binding)
    args.output.write_text(json.dumps(report, indent=2)+'\n')
    print('Verified supplemental pairs', len(report['supplementalPairs']))
