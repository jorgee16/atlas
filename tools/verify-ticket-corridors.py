"""Audit continuous ticket paths separately from the navigation engine's fastest routes."""
import argparse
import json
from collections import defaultdict
from pathlib import Path

from ticket_connections import rows, probe, plan


def corridor_plan(binding, tariff, config):
    audit = plan(config, binding, tariff)
    network = audit['publishedNetwork']
    lanes = audit['laneCodes']
    aliases = audit['aliases']
    gates = defaultdict(list)
    for kind, edge, _, _, _, _, event in rows(binding):
        if kind != 'crossing' or not event.startswith(('entry:', 'exit:')):
            continue
        role, net, station = event.split(':')
        edge = int(edge)
        if net == network:
            code = station
        elif net == config['network']:
            labels = aliases.get(station, [])
            code = lanes.get(edge) if len(labels) != 1 else labels[0]
            if not code:
                continue
        else:
            continue
        gates[role, code].append((edge, event))

    def endpoint(role, code):
        candidates = sorted(gates[role, code])
        if not candidates:
            return None
        if len({event for _,event in candidates}) != 1:
            raise ValueError(f'Ambiguous physical label for {role} {code}')
        return candidates[0][1], ','.join(str(edge) for edge,_ in candidates)

    # Belas PV. The local A9 ticket and the fixed A16 fee remain separate
    # inside the A9. The published through price already contains that fee.
    composite = '# inclusiveEntry.245151=pt-a9-linear:a16;brisa-published:1603;4220744'
    if composite not in binding.read_text().splitlines():
        raise ValueError('Missing reviewed Belas PV entry')
    gates['entry','1603'].append((245151, 'entry:pt-a9-linear:a16'))
    cases = []
    for net, a, b, *_ in sorted(rows(tariff)):
        if net != network:
            continue
        first, last = endpoint('entry', a), endpoint('exit', b)
        if first and last:
            cases.append(dict(id=f'{a}-{b}-ticket-path', start=first[1], goal=last[1],
                              expected=[first[0],last[0]]))
            if a == '1603':
                cases[-1]['access'] = 4220744
                cases[-1]['expected'].insert(0, 'ascendi:grande-lisboa:01')
    return dict(publishedNetwork=network, laneCodes=lanes, probes=cases)


def validate_lanes(cases, results):
    for case, result in zip(cases, results, strict=True):
        if case['id'] != result['id']:
            raise ValueError('Corridor cases out of order')
        if result['status'] != 'verified_four_classes':
            continue
        first, last = result['actualEndpoints']
        if (str(first) not in case['start'].split(',') or str(last) not in case['goal'].split(',')
                or case.get('access',first) != result['edges'][0][0] or last != result['edges'][-1][0]
                or result['events'] != case['expected']):
            raise ValueError('Corridor did not traverse the selected physical lanes')


def verify(graph, binary, assets, output):
    binding = assets/'toll-bindings/Portugal/mainland.csv'
    tariff = assets/'toll-fares/Portugal.csv'
    config = json.loads((Path(__file__).parent/'toll-binding-config/portugal-a9-section-fares.json').read_text())
    audit = corridor_plan(binding, tariff, config)
    result = probe(audit, graph, binary, assets, binding, tariff, corridor_search=True)
    validate_lanes(audit['probes'], result['results'])
    expected = {(a,b) for net,a,b,*_ in rows(tariff) if net == audit['publishedNetwork']}
    verified = {tuple(r['id'].split('-')[:2]) for r in result['results']
                if r['status']=='verified_four_classes'}
    if expected != verified:
        raise ValueError(f'Unproven published corridors: {sorted(expected - verified)[:20]}')
    result['scope'] = ('Existence of a continuous directed path on reviewed spans. '
                       'Not the default route or a door-to-door quote.')
    print('Independent corridor proofs', result['counts'])
    output.write_text(json.dumps(result, separators=(',', ':'))+'\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('graph','binary','assets','output'):
        parser.add_argument('--'+name, type=Path, required=True)
    verify(**vars(parser.parse_args()))
