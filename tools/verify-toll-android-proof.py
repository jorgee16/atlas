#!/usr/bin/env python3
"""Validate exported real-graph JNI quotes and the rendered route-preview evidence."""
import json
import csv
from pathlib import Path
import sys

root = Path(sys.argv[1])
cases = json.loads((root / 'a5-native-quotes.json').read_text())
if len(cases) < 560:
    raise ValueError('Missing carriageway/class/after-plaza/full-IKEA cases')
fixture_root=Path(__file__).resolve().parents[1]/'android/native-app/src/androidTest/assets/tolls'
new_expected={r['id']:r for name in ('a1-ticket-cases.csv','a1-network-cases.csv','issue-2-approach-cases.csv','a5-access-cases.csv','a9-network-cases.csv')
              for r in csv.DictReader((fixture_root/name).open(),delimiter=';')}
new_cases=set()
ascendi_expected={r['id']:r for r in csv.DictReader((fixture_root/'ascendi-national-fixed-cases.csv').open(),delimiter=';')}
ascendi_cases=set()
a41_expected={r['id']:r for r in csv.DictReader((fixture_root/'a41-mainline-cases.csv').open(),delimiter=';')}
a41_cases=set()
classes = set()
ikea_cases = set()
a28_expected = {r['id']: r for r in csv.DictReader((Path(__file__).resolve().parents[1] /
    'android/native-app/src/androidTest/assets/tolls/a28-mainline-cases.csv').open(), delimiter=';')}
a28_cases = set()
a16_expected = {r['id']: r for r in csv.DictReader((Path(__file__).resolve().parents[1] /
    'android/native-app/src/androidTest/assets/tolls/a16-mainline-cases.csv').open(), delimiter=';')}
a16_cases = set()
for case in cases:
    before, after = case['before'], case['after']
    for field in ['points', 'edgeIndexes', 'maneuvers', 'distanceMeters',
                  'durationSeconds', 'visualProtectedPoints']:
        if before.get(field) != after.get(field):
            raise ValueError('Pricing changed authoritative navigation: ' + field)
    if case['id'].startswith('plaza-'):
        classes.add(after['tollVehicleClass'])
        expected = 1.60 if after['tollVehicleClass'] == 1 else 3.10
        if after['tollPricing'] != 'exact' or abs(after['tollAmount'] - expected) > 1e-9:
            raise ValueError('Incorrect real A5 quote: ' + case['id'])
    elif case['id'].startswith('after-plaza-'):
        if after['tollPricing'] != 'exact' or after['tollAmount'] != 0:
            raise ValueError('An already passed plaza was charged again')
    elif case['id'].startswith('ikea-loures-2645-575-'):
        klass=after['tollVehicleClass']
        expected=1.60 if klass==1 else 3.10
        if after['tollPricing']!='exact' or abs(after['tollAmount']-expected)>1e-9 or after['distanceMeters']<30000:
            raise ValueError('Incorrect full IKEA itinerary quote: '+case['id'])
        charges=after['tollRoads']
        if len(charges)!=1 or charges[0].get('chargeId')!='brisa:0501':
            raise ValueError('Full IKEA route must retain its one physical crossing')
        ikea_cases.add(case['id'])
    elif case['id'].startswith('a28-'):
        expected = a28_expected[case['id']]
        if (after['tollPricing'] != 'exact' or abs(after['tollAmount'] - float(expected['expectedAmount'])) > 1e-9
                or after['tollVehicleClass'] != int(expected['class'])):
            raise ValueError('Incorrect A28 physical crossing quote: '+case['id'])
        if case['id'].startswith('a28-both-'):
            if after['distanceMeters'] < 20000 or {r['chargeId'] for r in after['tollRoads']} != {'vialivre:a28:angeiras','vialivre:a28:povoa'}:
                raise ValueError('Both A28 collection facilities and the real intervening route are required')
        a28_cases.add(case['id'])
    elif case['id'] in a16_expected:
        expected = a16_expected[case['id']]
        if (after['tollPricing'] != expected['expectedPricing'] or abs(after['tollAmount'] - float(expected['expectedAmount'])) > 1e-9
                or after['tollVehicleClass'] != int(expected['class'])):
            raise ValueError('Incorrect A16 physical crossing quote: '+case['id'])
        if case['id'].startswith('a16-unflagged-'):
            if before['hasTolls'] or before['tolledMeters'] != 0 or not after['hasTolls'] or after['tollPricing'] != 'exact':
                raise ValueError('A verified Ranholas crossing was hidden by a stale graph flag')
        a16_cases.add(case['id'])
    elif case['id'] in new_expected:
        expected=new_expected[case['id']]
        if expected['expectedPricing']=='exact':
            if after['tollPricing']!='exact' or abs(after['tollAmount']-float(expected['expectedAmount']))>1e-9:
                raise ValueError('Incorrect reviewed approach/ticket quote: '+case['id'])
            if case['id'].startswith('a1-'):
                parts=case['id'].split('-')
                entry, exit_id = parts[2:4] if case['id'].startswith('a1-network-') else ('0117', '0122')
                expected_ids = [f'brisa-published:{entry}:{exit_id}']
                if entry == '0118' and exit_id in {'0134','0112','0113','0114','0115','0116','0117'}:
                    expected_ids = ['brisa-published:0118:0119', f'brisa-published:0119:{exit_id}']
                if [v['chargeId'] for v in after['tollRoads']] != expected_ids:
                    raise ValueError('Incorrect A1 ticket sequence: '+case['id'])
        elif expected['expectedPricing']=='incomplete':
            if after['tollPricing']=='exact' or after.get('tollPricingReason')!='unreviewed_edge':
                raise ValueError('A known A1 graph/source gap was incorrectly confirmed: '+case['id'])
            if after.get('hasTolls') and after.get('tollAmount')==0:
                raise ValueError('An incomplete A1 toll trip was represented as zero')
        elif expected['expectedPricing']=='none':
            if after['tollPricing']!='none' or after['tollAmount']!=0 or not after['tollFreeVerified']:
                raise ValueError('A reviewed start after the access gate was charged: '+case['id'])
        elif after['tollPricing']!='unavailable' or after['tollAmount'] is not None:
            raise ValueError('Starting inside a paid network cannot invent an entry or zero')
        if after['tollVehicleClass']!=int(expected['class']):
            raise ValueError('Wrong class in a reviewed quote: '+case['id'])
        if case['id'].startswith(('a5-oeiras-i-','a5-carcavelos-i-')) and after['tollAmount']>0:
            charge='brisa:0504' if case['id'].startswith('a5-oeiras-i-') else 'brisa:0502'
            if [v['chargeId'] for v in after['tollRoads']]!=[charge]:
                raise ValueError('Wrong physical access plaza: '+case['id'])
        if case['id'].startswith('a5-oeiras-ii-'):
            free=float(expected['expectedAmount'])==0
            if (after['tollFreeVerified']!=free or
                [v['chargeId'] for v in after['tollRoads']]!=([] if free else ['brisa:0505'])):
                raise ValueError('Incorrect Oeiras II crossing: '+case['id'])
        if case['id'].startswith(('a9-','a16-a9-')) and expected['expectedPricing']=='exact':
            if not any(v['chargeId'].startswith('pt-a9-linear:') and v['road']=='A9 / CREL' for v in after['tollRoads']):
                raise ValueError('Missing reviewed, named A9 network charge: '+case['id'])
            if case['id'].startswith('a16-a9-') and sum(v['chargeId']=='ascendi:grande-lisboa:01' for v in after['tollRoads'])!=1:
                raise ValueError('Idanha must remain one separate physical charge: '+case['id'])
        if case['id'].startswith('a16-local-idanha-') and [v['chargeId'] for v in after['tollRoads']]!=['ascendi:grande-lisboa:01']:
            raise ValueError('Wrong local Idanha plaza: '+case['id'])
        new_cases.add(case['id'])
    elif case['id'] in a41_expected:
        expected = a41_expected[case['id']]
        if after['tollVehicleClass'] != int(expected['class']):
            raise ValueError('Wrong A41 vehicle class: '+case['id'])
        if expected['expectedPricing'] == 'exact':
            parts = case['id'].split('-')
            stations = ([int(parts[2])] if parts[1] == 'gate' else
                        list(range(3, 10) if parts[2] == 'east' else range(9, 2, -1)))
            amount = float(expected['expectedAmount'])
            if (after['tollPricing'] != 'exact' or after['tollAmount'] != amount
                    or after['tollFreeVerified'] != (amount == 0)
                    or [r['chargeId'] for r in after['tollRoads']] !=
                    [f'ascendi:grande-porto:{station:02d}' for station in stations]):
                raise ValueError('A41 price, class exemption or crossing order is wrong: '+case['id'])
        elif (after['tollPricing'] == 'exact' or after['tollFreeVerified']
              or after.get('tollPricingReason') != 'unreviewed_edge'):
            raise ValueError('An unreviewed A41 approach was certified: '+case['id'])
        a41_cases.add(case['id'])
    elif case['id'] in ascendi_expected:
        expected=ascendi_expected[case['id']]
        charge_parts=case['id'].removeprefix('national-').split('-edge-',1)[0].split('-')
        expected_charge='ascendi:'+ '-'.join(charge_parts[1:-1]) + ':' + charge_parts[-1]
        if (after['tollPricing']!='exact'
                or abs(after['tollAmount']-float(expected['expectedAmount']))>1e-9
                or after['tollVehicleClass']!=int(expected['class'])):
            raise ValueError('Incorrect national Ascendi physical crossing quote: '+case['id'])
        expected_charges=[expected_charge]
        if case['id'].startswith('a29-corridor-'):
            expected_charges=['ascendi:costa-de-prata:0'+str(i) for i in (4,5,6,7)]
            if '-south-' in case['id']: expected_charges.reverse()
            if after['distanceMeters']<39000:
                raise ValueError('Missing full A29 mainline traversal: '+case['id'])
        if [v['chargeId'] for v in after['tollRoads']] != expected_charges:
            raise ValueError('Wrong national Ascendi collection point: '+case['id'])
        ascendi_cases.add(case['id'])
    elif after['tollPricing'] == 'exact':
        raise ValueError('Unreviewed city approaches were certified')
if new_cases!=set(new_expected):
    raise ValueError('Missing A1/approach proof cases')
if ascendi_cases!=set(ascendi_expected):
    raise ValueError('Missing national Ascendi road/direction/class proof cases')
if a41_cases!=set(a41_expected):
    raise ValueError('Missing A41 carriageway, class or unreviewed approach cases')
if classes != {1, 2, 3, 4}:
    raise ValueError('Missing vehicle classes')
expected_ikea={f'ikea-loures-2645-575-{origin}-class-{klass}' for origin in ('south','north') for klass in (1,2,3,4)}
if ikea_cases!=expected_ikea:
    raise ValueError('Missing full IKEA origins/classes')
if a28_cases != set(a28_expected):
    raise ValueError('Missing A28 class/direction/after-gantry cases')
if a16_cases != set(a16_expected):
    raise ValueError('Missing A16 class/direction/after-plaza/unflagged crossing cases')
unavailable = json.loads((root / 'unavailable-crossing-quotes.json').read_text())
if len(unavailable) != 2 or {r['id'] for r in unavailable} != {'ranholas-missing-tariff','ranholas-unsupported-class'}:
    raise ValueError('Missing real JNI unavailable-price regressions')
for case in unavailable:
    before, after = case['before'], case['after']
    if not after['hasTolls'] or after['tollPricing'] != 'unavailable' or after['tollAmount'] is not None:
        raise ValueError('A missing tariff/class was represented as a free journey')
    for field in ['points','edgeIndexes','maneuvers','distanceMeters','durationSeconds','visualProtectedPoints']:
        if before.get(field) != after.get(field):
            raise ValueError('Unavailable pricing changed navigation: '+field)
route = json.loads((root / 'a5-preview-route.json').read_text())
if route['tollPricing'] != 'exact' or abs(route['tollAmount'] - 1.60) > 1e-9 or route['distanceMeters']<30000:
    raise ValueError('Route preview differs from the validated class-1 quote')
png = root / 'a5-exact-route-preview.png'
if not png.is_file() or png.read_bytes()[:8] != b'\x89PNG\r\n\x1a\n':
    raise ValueError('Missing Android MapLibre screenshot')
ikea_png=root/'ikea-loures-exact-route-preview.png'
if not ikea_png.is_file() or ikea_png.read_bytes()[:8]!=b'\x89PNG\r\n\x1a\n':
    raise ValueError('Missing full IKEA route Android screenshot')
if 'confirmed' not in (root / 'a5-preview-text.txt').read_text():
    raise ValueError('Confirmed pricing is absent from the Android UI')
options=json.loads((root/'issue-2-ui-options.json').read_text())
if not any(r['tollPricing']=='exact' and abs(r['tollAmount']-3.)<1e-9 and
           any(t['chargeId']=='pt-a9-linear:queluz:loures' for t in r['tollRoads']) for r in options):
    raise ValueError('The actual accepted A16/IC19/A9 Android alternative is not confirmed')
for name,amount in [('issue-2-a16-a9',2.80),('issue-2-a9-alverca',3.75),('issue-2-a1-historical',8.25)]:
    checked=json.loads((root/(name+'-route.json')).read_text())
    if checked['tollPricing']!='exact' or abs(checked['tollAmount']-amount)>1e-9:
        raise ValueError('Actual Android network preview differs from its verified fare: '+name)
    if name=='issue-2-a1-historical' and (checked['distanceMeters']<88000 or
            [r['chargeId'] for r in checked['tollRoads']]!=['brisa-published:0134:0117']):
        raise ValueError('Historical-source preview must retain the actual Grijo/Coimbra Norte journey')
    screenshot=root/(name+'-preview.png')
    if not screenshot.is_file() or screenshot.read_bytes()[:8]!=b'\x89PNG\r\n\x1a\n':
        raise ValueError('Missing actual Android network screenshot: '+name)
print(f'Validated {len(cases)+len(unavailable)} actual Portugal JNI price cases and Android preview evidence')
