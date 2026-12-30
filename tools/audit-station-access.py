"""Reproduce the reviewed station-lane checks on the expanded Android tables.

A physical node is a witness for one directed lane only. No nearest-name
fallback, synthetic reverse gates or route-specific price overrides.
"""
import argparse
import csv
import hashlib
import json
import runpy
import subprocess
import tempfile
from collections import defaultdict, deque
from pathlib import Path

from ticket_connections import rows
from toll_free_geometry import _project, _projections

TOOLS = Path(__file__).resolve().parent
CONFIG = TOOLS/'toll-binding-config'
routes = runpy.run_path(str(TOOLS/'verify-national-toll-random.py'))
inspect = runpy.run_path(str(TOOLS/'inspect-toll-edge.py'))['inspect']
ASSETS = routes['ASSETS']
NET = 'brisa-published'
MARK = '# Station review 0124 Santarém'
# Only these short approaches lie *outside* the ticket. Some end exactly
# at a collection node on the next edge (offset zero, half-open traversal).
EXTERIOR = {3835103, 1494833, 2551954, 6998415, 6998413, 4126545}


def reach(seed, arcs):
    seen = set(seed)
    queue = deque(seed)
    while queue:
        for node in arcs[queue.popleft()] - seen:
            seen.add(node)
            queue.append(node)
    return seen


def check_direction(links, gates, anchors_in, anchors_out):
    forward, reverse = defaultdict(set), defaultdict(set)
    for a,b in links.values():
        forward[a].add(b)
        reverse[b].add(a)
    from_paid = reach(anchors_in, forward)
    to_paid = reach(anchors_out, reverse)
    entries, exits = set(), set()
    for i,(a,b,role) in gates.items():
        if (b in to_paid, a in from_paid) != (role == 'entry', role == 'exit'):
            raise ValueError(f'No unique paid side on lane {i}')
        if role == 'entry':
            entries.add(b)
        else:
            exits.add(a)
    # No disconnected spurs and no backtracking through a gate. At least
    # one end of every added chain must reach the previously checked network
    # or the corresponding directed entrance/exit.
    start = reach(anchors_in | entries, forward)
    end = reach(anchors_out | exits, reverse)
    for i,(a,b) in links.items():
        if a not in start or b not in end:
            raise ValueError(f'Disconnected ticket span {i}')


def audit(graph, binary):
    binding = ASSETS/'toll-bindings/Portugal/mainland.csv'
    tariff = ASSETS/'toll-fares/Portugal.csv'
    data = binding.read_bytes()
    base, marker, extension = data.partition(MARK.encode())
    if not marker or hashlib.sha256(base).hexdigest() != 'a3d5cd3f7b51d88e99c8ade7b54c3c8efe45381e10467da5ffe56699f22cd9bc':
        raise ValueError('Unrecognised pre-review mainland network')
    fresh = {int(l.split(';')[1]) for l in extension.decode().splitlines() if l.startswith('coverage;')}
    census = CONFIG/'portugal-cascais-approaches.source.json'
    if routes['sha'](census) != '720c89ba17944888775d4da6ab9bbb88410fdeb03e0f11a1264b06ff0bc5585b':
        raise ValueError('Changed OSM collection census')
    points = {p['id']:(p['lat'],p['lon']) for p in json.loads(census.read_text())['chargeCandidates']}
    with (CONFIG/'portugal-station-lanes.csv').open() as source:
        lanes = list(csv.DictReader(source, delimiter=';'))
    by_edge = {int(l['edge']):l for l in lanes}
    nodes = {int(l['osmNode']) for l in lanes}
    stations = {l['station'] for l in lanes}
    if (len(stations)!=59 or len(lanes)!=223 or len(nodes)!=len(lanes) or len(by_edge)!=len(lanes)
            or not nodes <= points.keys() or not (by_edge.keys() | EXTERIOR) <= fresh):
        raise ValueError('Lost or duplicated station evidence')
    reviewed = json.loads((CONFIG/'portugal-station-review.json').read_text())['stations']
    if set(reviewed)!=stations:
        raise ValueError('Missing physical identity evidence')
    labels = dict(l[2:].split('=',1) for l in tariff.read_text().splitlines() if l.startswith('# stationName.'))
    if any(labels.get(f'stationName.{NET}.{s}') != reviewed[s]['label'] for s in stations):
        raise ValueError('Station label missing from Android')
    anchors_in, anchors_out = set(),set()
    old_gates = {i for kind,i,*_ in rows(binding) if kind=='crossing'}
    for kind,i,a,b,_,_,network in rows(binding):
        if kind=='network' and network==NET and int(i) not in fresh and i not in old_gates:
            anchors_in.add(int(b))
            anchors_out.add(int(a))
    links,gates,checks = {},{},[]
    # A connector must not bypass any candidate that is absent from both
    # the current review and the old, paired collection evidence.
    old_sites = {12530222023:197630,12530222024:197631,692965679:6282392,8274044822:58189}
    # Existing Coina, Ermesinde and Tornada ramp booths lie near the mainline.
    if not set(old_sites.values()) <= {int(i) for i in old_gates}:
        raise ValueError('Missing pre-existing adjacent plaza')
    excluded = nodes | old_sites.keys()
    unassigned = [p for site,p in points.items() if site not in excluded]
    inspected = inspect(graph,min(fresh),binding,batch=fresh)
    for i,edge in inspected.items():
        a,b,length = edge['fromNode'],edge['toNode'],edge['meters']
        if not edge['drive'] or not edge['covered'] or edge['roadFlags'] not in (0,2,4,6):
            raise ValueError(f'Invalid access {i}')
        expected = []
        if i in by_edge:
            row = by_edge[i]
            role,offset = row['role'],float(row['offsetMeters'])
            event = f"{role}:{NET}:{row['station']}"
            if role not in ('entry','exit') or not 0 <= offset < length:
                raise ValueError(f'Invalid lane interval {i}')
            point = points[int(row['osmNode'])]
            projections, extent = _projections((0.,0.), _project(edge['polyline'],point))
            deviation,along,*_ = min(projections)
            if deviation>2.5 or extent<=0 or abs(length*along/extent-offset)>0.5:
                raise ValueError(f'Collection offset not supported by geometry {i}')
            expected.append(('crossing',a,b,offset,length,event))
            lo,hi = (offset,length) if role=='entry' else (0.,offset)
            if hi>lo:
                expected.append(('network',a,b,lo,hi,NET))
            gates[i]=(a,b,role)
            checks.append(f'{i};{a};{b};{offset:.9f};{event}')
        elif i not in EXTERIOR:
            expected.append(('network',a,b,0.,length,NET))
            links[i]=(a,b)
            line = edge['polyline']
            origin = line[0]
            nearby = [p for p in unassigned if abs(p[0]-origin[0])*110000 < length+100
                      and abs(p[1]-origin[1])*80000 < length+100]
            projected = _project(line,origin)
            for point in _project(nearby,origin):
                distances,_ = _projections(point,projected)
                if not distances or min(distances)[0] < 35:
                    raise ValueError(f'Unresolved collection near ticket link {i}')
        actual = [(kind,int(u),int(v),float(x),float(y),name)
                  for kind,_,u,v,x,y,name in edge['events']]
        if expected != actual:
            raise ValueError(f'Incorrect direction, event or span on edge {i}')
    check_direction(links,gates,anchors_in,anchors_out)
    with tempfile.TemporaryDirectory() as tmp:
        cases = Path(tmp)/'lanes.csv'
        cases.write_text('edge;start;end;offset;event\n'+'\n'.join(sorted(checks))+'\n')
        hashes = Path(tmp)/'digests'
        hashes.write_text(''.join(f"{n};{routes['sha'](graph/n)}\n" for n in routes['FILES']))
        observed = json.loads(subprocess.check_output([binary,graph,'Portugal',ASSETS/'tolls/Portugal.csv',
            ASSETS/'toll-charges/Portugal.csv',binding,hashes,cases,tariff,'--lane-probe']))
    if sorted(observed)!=sorted(gates):
        raise ValueError('Missing native lane test')
    return dict(stations=sorted(stations),lanes=len(gates),ticketLinks=len(links),
                exteriorLinks=len(EXTERIOR),
                exitOnly=sorted(stations-{r['station'] for r in lanes if r['role']=='entry'}),
                entryOnly=sorted(stations-{r['station'] for r in lanes if r['role']=='exit'}))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('binary','graph','output'):
        parser.add_argument('--'+key,type=Path,required=True)
    args = parser.parse_args()
    result = audit(args.graph,args.binary)
    args.output.write_text(json.dumps(result,indent=2)+'\n')
    print(result)
