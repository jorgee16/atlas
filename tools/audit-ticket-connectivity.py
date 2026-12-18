"""Diagnose directed ticket gaps in Android assets without claiming route proof.

A connected candidate still needs graph validation, legal turns, access checks,
actual route replay and correct vehicle class. Missing network intervals can
cause false negatives. Never write mappings or alter a price from this audit.
"""
import argparse
import csv
import hashlib
import json
import re
from collections import Counter, defaultdict, deque
from pathlib import Path


def expanded(root, seed):
    data = (root / seed).read_bytes()
    path = root / 'toll-stations' / 'Portugal' / (hashlib.sha256(data).hexdigest()+'.csv')
    return path if path.exists() else root / seed


def rows(path):
    with path.open(encoding='utf-8') as src:
        items = csv.reader((line for line in src if not line.startswith('#')), delimiter=';')
        next(items)
        yield from items


def audit(bindings, fares):
    events = defaultdict(list)
    spans = []
    entries, exits = set(), set()
    for kind, edge, start, end, a, b, label in rows(bindings):
        if kind == 'crossing' and label.startswith(('entry:', 'exit:')):
            role, net, station = label.split(':')
            (entries if role == 'entry' else exits).add((net, station))
            events[edge].append((float(a), role, net, station))
        elif kind == 'network':
            spans.append((label, edge, start, end, float(a), float(b)))

    starts, outgoing = defaultdict(list), defaultdict(list)
    for net, edge, start, end, a, b in spans:
        gates = [g for g in events[edge] if a <= g[0] <= b]
        if any(n != net or offset != (a if role == 'entry' else b)
               for offset, role, n, _ in gates):
            continue
        entry = [s for _, role, _, s in gates if role == 'entry']
        exit_ids = [s for _, role, _, s in gates if role == 'exit']
        if len(entry) > 1 or len(exit_ids) > 1:
            continue
        arc = (end, exit_ids[0] if exit_ids else None)
        if entry:
            starts[net, entry[0]].append(arc)
        elif a == 0:
            outgoing[net, start].append(arc)

    reachable = set()
    for (net, station), first in starts.items():
        queue, seen = deque(first), set()
        while queue:
            node, dest = queue.popleft()
            if dest is not None:
                reachable.add((net, station, dest))
            elif node not in seen:
                seen.add(node)
                queue.extend(outgoing[net, node])

    seen_pairs = set()
    for net, src, dest, *prices in rows(fares):
        key = net, src, dest
        if not all(key) or key in seen_pairs:
            raise ValueError(f'Invalid or duplicate directed fare {key}')
        seen_pairs.add(key)
        if len(prices) != 4 or any(not re.fullmatch(r'[0-9]+(?:[.][0-9]{1,2})?', price)
                                   for price in prices):
            raise ValueError(f'Incomplete or invalid class 1–4 prices for {key}')
        missing = []
        if (net, src) not in entries:
            missing.append('entry')
        if (net, dest) not in exits:
            missing.append('exit')
        status = ('missing_' + '_'.join(missing) if missing else
                  'candidate' if (net, src, dest) in reachable else 'no_continuous_span')
        yield dict(network=net, entry=src, exit=dest, status=status)



def blockers(pairs):
    """Count unique affected pairs per station. Never sum overlapping impacts."""
    impacts = defaultdict(Counter)
    for pair in pairs:
        state = pair['status']
        if not state.startswith('missing_'):
            continue
        roles = state.split('_')[1:]
        stations = set()
        for role in roles:
            station = pair['network'], pair[role]
            impacts[station][role] += 1
            stations.add(station)
        for station in stations:
            impacts[station]['affected'] += 1
            if len(stations) == 1:
                impacts[station]['soleStation'] += 1
    return [dict(network=n, station=s, **c) for (n, s), c in sorted(
        impacts.items(), key=lambda item: (-item[1]['soleStation'], -item[1]['affected'], item[0]))]


def regressions(previous, current):
    def index(pairs):
        return {(p['network'], p['entry'], p['exit']): p['status'] for p in pairs}
    old, new = index(previous), index(current)
    if not old:
        raise ValueError('Empty reference matrix')
    for key, before in old.items():
        after = new.get(key)
        if before == after:
            continue
        if (after is None or before == 'candidate' or
                (after.startswith('missing_') and
                 set(after.split('_')[1:]) - set(before.split('_')[1:]))):
            yield dict(pair=key, before=before, after=after)


def compare_proof(folder, binding, tariff, pairs):
    """Compare archived route proofs to the bundled tables, without promoting candidates."""
    from decimal import Decimal

    def load(name):
        return json.loads((folder / (name + '.json')).read_text(), parse_float=Decimal)

    def verify(condition, message):
        if not condition:
            raise ValueError(message)

    def digest(path):
        return hashlib.sha256(path.read_bytes()).hexdigest()

    def index(records, key):
        data = {key(r): r for r in records}
        verify(len(data) == len(records), 'Duplicate proof identity')
        return data

    report = load('combined-fixed-matrix/summary')
    verify(report['bindingsSha256'] == digest(binding), 'Wrong binding revision')
    graph = dict(line[8:].strip().split('=', 1) for line in binding.read_text().splitlines()
                 if line.startswith('# graph.'))
    verify(len(graph) == 7 and graph == report['graphDigests'], 'Graph identity mismatch')
    verify(report['navigationUnchangedByPricing'] is True, 'Pricing affected routing')
    source = folder / 'Portugal.north-pilot-fares.csv'
    verify(report['catalogs']['toll-fares'] == digest(source), 'Wrong evidence fare revision')
    key = lambda row: tuple(row[:3])
    bundled = index(list(rows(tariff)), key)
    archived = index(list(rows(source)), key)
    for k, row in bundled.items():
        verify(archived.get(k) == row, f'Missing or changed tariff {k}')
    events = defaultdict(set)
    for kind, edge, *fields in rows(binding):
        if kind == 'crossing':
            events[int(edge)].add(fields[-1])

    coverage = load('national-release-coverage')
    lane = lambda r: (r['entryEdge'], r['exitEdge'])
    ordinary = index(load('ordinary-route-certification'), lane)
    final = index(load('release-candidate-routes'), lane)
    rejected = index(load('unconfirmed-split-tickets'), lane)
    verify(ordinary.keys() == final.keys() and len(final) == coverage['ordinaryAttempted'] > 0,
           'Missing route records')
    verify(set(rejected) == {k for k, r in final.items() if r['exact'] is False},
           'Unaccounted rejected tickets')
    passed, blocked = set(), []
    roads = defaultdict(Counter)
    for k, row in final.items():
        original = ordinary[k]
        entry, exit_id = row['entry'], row['exit']
        verify((entry, exit_id) == (original['entry'], original['exit']), f'Wrong station pair {k}')
        first, last = 'entry:brisa-published:'+entry, 'exit:brisa-published:'+exit_id
        verify(first in events[k[0]] and last in events[k[1]], f'Unmapped directed event {k}')
        if row['exact'] is False:
            negative = rejected[k]
            verify(not row['prices'] and negative['negativeClassChecks'] == 4 and
                   negative['events'] == original['events'] and negative['events'] != [first, last],
                   f'Unverified split ticket {k}')
            blocked.append(negative)
            roads[original['road']]['split'] += 1
            continue
        verify(row['exact'] is True and original['events'] == [first, last], f'Unexpected gates {k}')
        pair = ('brisa-published', entry, exit_id)
        verify(pair in bundled and list(map(Decimal, bundled[pair][3:])) == row['prices'],
               f'Four-class mismatch {pair}')
        passed.add(pair)
        roads[original['road']]['matched'] += 1
    verify(len(final)-len(blocked) == coverage['ordinaryExact'], 'Inconsistent matched count')
    missing = index(load('national-station-missing-roles'), lambda r: r['station'])
    ranking = blockers(pairs)
    for item in ranking:
        identifier = item['network'] + ':' + item['station']
        evidence = missing[identifier]
        verify(all(not item.get(role) or evidence[role+'Mapped'] is False
                   for role in ('entry', 'exit')), f'Conflicting station evidence {identifier}')
        item.update(names=evidence['officialNames'], roads=evidence['officialRoads'])
    return dict(matchedLanes=len(final)-len(blocked), matchedDirectedPairs=len(passed),
                classComparisons=4*(len(final)-len(blocked)), blockedSplits=blocked,
                byRoad=roads, stationPriorities=ranking,
                archivedOnlyPairs=sorted(archived.keys()-bundled.keys()))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('assets', type=Path)
    parser.add_argument('--baseline', type=Path, help='Previous audit JSON')
    parser.add_argument('--proof', type=Path, help='Extracted station-recovery directory')
    opts = parser.parse_args()
    binding = expanded(opts.assets, 'toll-bindings/Portugal/mainland.csv')
    tariff = expanded(opts.assets, 'toll-fares/Portugal.csv')
    pairs = list(audit(binding, tariff))
    proof = compare_proof(opts.proof, binding, tariff, pairs) if opts.proof else None
    if not pairs:
        parser.error('No published fares')
    losses = list(regressions(json.loads(opts.baseline.read_text())['pairs'], pairs)) if opts.baseline else []
    print(json.dumps({'diagnosticOnly': True, 'counts': {
        n: Counter(p['status'] for p in pairs if p['network'] == n)
        for n in sorted({p['network'] for p in pairs})}, 'blockers': blockers(pairs),
        'regressions': losses, 'proof': proof, 'pairs': pairs}, indent=2))
    if losses:
        raise SystemExit(1)
