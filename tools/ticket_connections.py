"""Read-only cross-network audit. Published labels never override actual events."""
import argparse
import csv
import hashlib
import json
import subprocess
import tempfile
from collections import Counter, defaultdict
from decimal import Decimal
from pathlib import Path


def rows(path):
    with path.open(encoding='utf-8') as stream:
        table = csv.reader((s for s in stream if not s.startswith('#')), delimiter=';')
        next(table)
        yield from table


def crosswalk(config, prices):
    if config.get('reviewed') is not True or config['classes'] != [1, 2, 3, 4]:
        raise ValueError('Unreviewed station equivalence or invalid classes')
    network = config['network']
    (published,) = config['publishedLabels']
    labels = defaultdict(set)
    checked = set()
    for item in config['crosschecks']:
        local = network, item['entry'], item['exit']
        amounts = tuple(map(Decimal, item['classes']))
        if len(amounts) != 4 or prices.get(local) != amounts:
            raise ValueError(f'Local price mismatch {local}')
        for a,b in [[item['publishedEntry'],item['publishedExit']], *item.get('alsoPublished',[])]:
            if prices.get((published,a,b)) != amounts:
                raise ValueError(f'Directed published fare mismatch {a} to {b}')
            labels[local[1]].add(a)
            labels[local[2]].add(b)
            checked.add((a,b))
    if not checked:
        raise ValueError('No directed crosschecks')
    return labels, checked


def plan(config, binding, tariff):
    prices = {}
    for net,a,b,*values in rows(tariff):
        key = net,a,b
        if key in prices or len(values) != 4:
            raise ValueError(f'Invalid fare row {key}')
        prices[key] = tuple(map(Decimal, values))
        if any(not v.is_finite() or v < 0 or v != v.quantize(Decimal('0.01'))
               for v in prices[key]):
            raise ValueError(f'Invalid monetary amount {key}')
    labels, checked = crosswalk(config, prices)
    (published,) = config['publishedLabels']
    local = config['network']
    gates = defaultdict(list)
    for kind,edge,start,end,_,_,event in rows(binding):
        if kind == 'crossing' and event.startswith(('entry:', 'exit:')):
            role,net,station = event.split(':')
            gates[role,net,station].append((int(edge), int(start if role=='entry' else end)))
    lanes = {}
    for line in binding.read_text().splitlines():
        if line.startswith('# throughLane.'):
            index, targets = line.split('=',1)
            edge = int(index.rsplit('.',1)[1])
            source, target = targets.split(';')
            net, station = source.split(':')
            matrix, code = target.split(':')
            if (net != local or matrix != published or code not in labels[station] or
                    edge in lanes or not any(e == edge for role in ('entry','exit')
                                            for e,_ in gates[role,net,station])):
                raise ValueError(f'Invalid lane equivalence {line}')
            lanes[edge] = code
    probes, deferred = [], []
    for station,codes in sorted(labels.items()):
        for role,other in [('entry','exit'),('exit','entry')]:
            source = gates[role,local,station]
            if not source:
                continue
            for net,a,b in sorted(prices):
                here,there = (a,b) if role=='entry' else (b,a)
                target = gates.get((other,published,there))
                if net != published or here not in codes or not target:
                    continue
                eligible = source
                if len(codes) != 1:
                    eligible = [lane for lane in source if lanes.get(lane[0]) == here]
                    if not eligible:
                        deferred.append([a,b])
                        continue
                # One deterministic lane pair per direction for discovery only.
                u,v = min(eligible),min(target)
                first,last = f'{local}:{station}', f'{published}:{there}'
                if role == 'exit':
                    u,v,first,last = v,u,last,first
                probes.append(dict(id=f'{a}-{b}-{u[0]}-{v[0]}',start=u[1],goal=v[1],
                                   endpoints=[u[0],v[0]],
                                   expected=['entry:'+first,'exit:'+last]))
    if not probes or len({p['id'] for p in probes}) != len(probes):
        raise ValueError('Empty or ambiguous probe list')
    return dict(diagnosticOnly=True, publishedNetwork=published, checkedPublishedPairs=len(checked),
                aliases={k:sorted(v) for k,v in labels.items()}, laneCodes=lanes,
                ambiguousPairs=deferred, probes=probes)


def published_plan(network, binding, tariff):
    """One deterministic directed lane pair for each distinct published pair."""
    gates = defaultdict(list)
    for kind,edge,start,end,_,_,event in rows(binding):
        if kind == 'crossing' and event.startswith(('entry:', 'exit:')):
            role,net,station = event.split(':')
            if net == network:
                gates[role,station].append((int(edge), int(start if role=='entry' else end)))
    probes = []
    for net,a,b,*_ in rows(tariff):
        if net != network or a == b or not gates['entry',a] or not gates['exit',b]:
            continue
        u,v = min(gates['entry',a]),min(gates['exit',b])
        probes.append(dict(id=f'{a}-{b}-{u[0]}-{v[0]}',start=u[1],goal=v[1],
                           endpoints=[u[0],v[0]],
                           expected=[f'entry:{net}:{a}',f'exit:{net}:{b}']))
    return dict(publishedNetwork=network,probes=probes)


def corridor(binding, probes, results):
    # Check every metre between the two directed events. A junction with
    # missing intervals must remain open even if the fare table has a price.
    spans, offsets = defaultdict(list), {}
    connectors = set()
    for line in binding.read_text().splitlines():
        if line.startswith('# throughCorridor.'):
            outer,inner,edges = line.split('=',1)[1].split(';')
            connectors.add((outer,inner,tuple(map(int,edges.split(',')))))
    for kind,edge,_,_,a,b,name in rows(binding):
        if kind == 'network':
            spans[int(edge)].append((Decimal(a),Decimal(b),name))
        elif kind == 'crossing':
            offsets[int(edge),name] = Decimal(a)
    for result in results:
        if result.get('unroutable'):
            continue
        p = probes[result['id']]
        expected = p['expected']
        if result['events'] != expected:
            continue
        if 'access' in p:
            if len(expected)!=3 or result['edges'][0][0]!=p['access']:
                raise ValueError('Missing fixed access on composite ticket')
            expected = expected[1:]
        # Parallel lanes can share the same plaza. Require unique events
        # on the route itself, never transfer a selected lane's offset.
        path = result['edges']
        positions = [[i for i,(edge,_) in enumerate(path) if (edge,event) in offsets]
                     for event in expected]
        if any(len(sites)!=1 for sites in positions) or positions[0][0]>=positions[1][0]:
            result['continuous'] = False
            result['ambiguousEndpoints'] = True
            continue
        path = path[positions[0][0]:positions[1][0]+1]
        first, last = path[0][0],path[-1][0]
        result['actualEndpoints'] = [first,last]
        networks = [event.split(':')[1] for event in expected]
        sequence, missing, foreign = [], [], []
        for i,(edge,dm) in enumerate(path):
            start = offsets[first,expected[0]] if i==0 else Decimal(0)
            end = offsets[last,expected[1]] if i==len(path)-1 else Decimal(dm)/10
            # The exit at offset zero contributes no ticket distance.
            if i==len(path)-1 and end==0:
                continue
            if end <= start:
                missing.append(edge)
                continue
            cursor = start
            for a,b,name in sorted(spans[edge]):
                a,b=max(a,start),min(b,end)
                if b<=a:
                    continue
                if a!=cursor:
                    missing.append(edge)
                if not sequence or sequence[-1]!=name:
                    sequence.append(name)
                if name != networks[0]:
                    foreign.append(edge)
                cursor=b
            if cursor!=end:
                missing.append(edge)
        result['missingIntervals'] = sorted(set(missing))
        result['networks'] = sequence
        if networks[0] == networks[1]:
            linked = sequence == networks[:1] or (
                len(sequence)==3 and sequence[::2]==networks and
                (networks[0],sequence[1],tuple(foreign)) in connectors)
        else:
            linked = sequence == networks
        result['continuous'] = not missing and linked and result['accessComplete']


def check_quotes(audit, tariff, results):
    """Compare every native through quote with its directed four-class source row."""
    prices = {(a,b): [int(Decimal(value)*100) for value in values]
              for net,a,b,*values in rows(tariff) if net == audit['publishedNetwork']}
    for result in results:
        if result.get('unroutable'):
            continue
        cents = result['classCents']
        if cents == [None]*4:
            continue
        pair = result['id'].split('-')[:2]
        for lane,code in zip(result.get('actualEndpoints',[]),pair):
            if audit.get('laneCodes',{}).get(lane,code) != code:
                raise ValueError(f"Different published plaza on observed lane: {result['id']}")
        if result.get('continuous') is not True or result['gaps']:
            raise ValueError(f"Quote without continuous ticket evidence: {result['id']}")
        a,b,_,_ = result['id'].split('-')
        if prices[a,b] != cents:
            raise ValueError(f"Native quote differs from published fares: {result['id']}")
        result['priceVerified'] = True


def analyse(probes, results):
    by_id = {r['id']:r for r in results}
    if len(by_id)!=len(results) or set(by_id)!={p['id'] for p in probes}:
        raise ValueError('Missing or duplicated route evidence')
    counts, gaps = Counter(), Counter()
    groups = defaultdict(list)
    for p in probes:
        result = by_id[p['id']]
        if result.get('unroutable'):
            state = 'unroutable'
        elif result['events'] != p['expected']:
            state = 'different_events'
        elif result['gaps']:
            state = 'unreviewed'
            signature = tuple(edge for edge,ref in result['gaps'])
            groups[signature].append(p['id'])
            gaps.update(set(signature))
        elif not result['continuous']:
            state = 'network_discontinuity'
            gaps.update(set(result.get('missingIntervals', [])))
        elif result.get('priceVerified'):
            state = 'verified_four_classes'
        else:
            state = 'requires_price_proof'
        counts[state] += 1
        result['status'] = state
    ranked = [dict(edges=key, cases=ids) for key,ids in
              sorted(groups.items(),key=lambda item: (-len(item[1]), item[0]))]
    return dict(counts=counts, sharedBlockers=gaps.most_common(), gapGroups=ranked, results=results)


def probe(plan, graph, binary, assets, binding, tariff, *, corridor_search=False):
    expected = dict(line[8:].strip().split('=',1) for line in binding.read_text().splitlines()
                    if line.startswith('# graph.'))
    files = {'nodes.bin','edges.bin','geometry.bin','roads.bin','strings.bin',
             'restrictions.bin','spatial-index.bin'}
    if set(expected) != files:
        raise ValueError('Incomplete graph identity')
    with tempfile.TemporaryDirectory() as tmp:
        hashes, cases = Path(tmp)/'hashes', Path(tmp)/'cases'
        with hashes.open('w') as stream:
            for name in sorted(files):
                with (graph/name).open('rb') as src:
                    digest = hashlib.file_digest(src,'sha256').hexdigest()
                if digest != expected[name]:
                    raise ValueError(f'Graph mismatch {name}')
                print(name,digest,sep=';',file=stream)
        with cases.open('w') as stream:
            print('id;start;goal',file=stream)
            for p in plan['probes']:
                line = [p['id'],p['start'],p['goal']]
                if corridor_search and 'access' in p:
                    line.append(p['access'])
                print(*line,sep=';',file=stream)
        result = subprocess.run([binary,graph,'Portugal',assets/'tolls/Portugal.csv',
            assets/'toll-charges/Portugal.csv',binding,hashes,cases,tariff,'--corridor-probe' if corridor_search else '--ticket-probe'],
            check=True,stdout=subprocess.PIPE)
        results = json.loads(result.stdout)
        corridor(binding,{p['id']:p for p in plan['probes']},results)
        check_quotes(plan,tariff,results)
        return analyse(plan['probes'],results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('assets','binding','tariff','config'):
        parser.add_argument(name,type=Path)
    parser.add_argument('--graph',type=Path)
    parser.add_argument('--binary',type=Path)
    parser.add_argument('--published-pairs',action='store_true')
    args = parser.parse_args()
    if bool(args.graph) != bool(args.binary):
        parser.error('Supply both --graph and --binary')
    audit = plan(json.loads(args.config.read_text()),args.binding,args.tariff)
    if args.published_pairs:
        audit = published_plan(audit['publishedNetwork'],args.binding,args.tariff)
    if args.graph:
        audit['routing'] = probe(audit,args.graph,args.binary,args.assets,args.binding,args.tariff)
    print(json.dumps(audit,indent=2))
