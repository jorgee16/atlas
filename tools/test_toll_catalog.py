import hashlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import struct
import unittest

ROOT=Path(__file__).resolve().parent

def module(name):
    spec=importlib.util.spec_from_file_location(name,ROOT/(name+'.py'))
    result=importlib.util.module_from_spec(spec);spec.loader.exec_module(result);return result

pack=module('toll-catalog');publisher=module('publish-toll-catalogs');graph_audit=module('audit-toll-graph')

class Missing(Exception):
    response={'Error':{'Code':'NoSuchKey'}}

class Storage:
    def __init__(self): self.objects={};self.writes=[]
    def get_object(self,Bucket,Key):
        if Key not in self.objects: raise Missing()
        data=self.objects[Key]
        return {'Body':io.BytesIO(data),'ETag':hashlib.sha256(data).hexdigest()}
    def put_object(self,**kwargs):
        key=kwargs['Key'];old=self.objects.get(key)
        if kwargs.get('IfNoneMatch')=='*' and old is not None: raise RuntimeError('Collision')
        if 'IfMatch' in kwargs and (old is None or hashlib.sha256(old).hexdigest()!=kwargs['IfMatch']): raise RuntimeError('Concurrent publication')
        self.objects[key]=kwargs['Body'];self.writes.append(key)

class CatalogTests(unittest.TestCase):
    def fixture(self,version=1):
        return f'# country=Testland\n# currency=JPY\n# year=2026\n# version={version}\n# fractionDigits=0\n# source=https://example.test/fixture\nroad;section;km;class1;class5\nT1;one;10;100;230\n'
    def test_production_manifest_binds_canonical_bytes(self):
        with tempfile.TemporaryDirectory() as temp:
            source=ROOT.parent/'android/native-app/src/main/assets/tolls/Portugal.csv'
            result=pack.package(source,Path(temp))
            self.assertEqual(151,result['sectionCount']);self.assertEqual([1,2,3,4],result['vehicleClasses'])
            self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(),result['sha256'])
    def test_publish_is_immutable_monotonic_and_manifest_last(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);source=root/'Testland.csv';source.write_text(self.fixture());pack.package(source,root)
            storage=Storage();publisher.publish(storage,'atlas-regions',root)
            self.assertEqual('toll-tariffs/Testland/manifest.json',storage.writes[-1])
            self.assertEqual(3,len(storage.writes))
            publisher.publish(storage,'atlas-regions',root);self.assertEqual(3,len(storage.writes))
            source.write_text(self.fixture(2));pack.package(source,root);publisher.publish(storage,'atlas-regions',root)
            self.assertEqual(2,json.loads(storage.objects['toll-tariffs/Testland/manifest.json'])['revision'])
            old=root/'toll-tariffs/Testland/1/manifest.json'
            (root/'toll-tariffs/Testland/manifest.json').write_bytes(old.read_bytes())
            with self.assertRaises(ValueError): publisher.publish(storage,'atlas-regions',root)
    def test_corrupt_or_conflicting_payload_cannot_be_published(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);source=root/'Testland.csv';source.write_text(self.fixture());pack.package(source,root)
            target=root/'toll-tariffs/Testland/1/table.csv';target.write_text('broken')
            storage=Storage()
            with self.assertRaises(ValueError): publisher.publish(storage,'atlas-regions',root)
            self.assertFalse(storage.writes)
    def test_invalid_class_duplicate_and_country_are_rejected(self):
        for text in [self.fixture().replace('class5','class1'),self.fixture()+'T1;one;2;1;2\n',self.fixture().replace('Testland','Elsewhere')]:
            with tempfile.TemporaryDirectory() as temp:
                source=Path(temp)/'Testland.csv';source.write_text(text)
                with self.assertRaises(ValueError): pack.package(source,Path(temp))

    def test_graph_audit_counts_only_directed_driving_toll_edges(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);strings=b'\0A5\0A2\0N1\0'
            (root/'strings.bin').write_bytes(b'RSTR'+struct.pack('<II',6,len(strings))+strings)
            roads=bytearray(b'RROD'+struct.pack('<III',6,3,36)+bytes(3*36))
            for i,(offset,flags) in enumerate([(1,4),(4,4),(7,0)]):
                struct.pack_into('<I',roads,16+i*36+4,offset);struct.pack_into('<I',roads,16+i*36+32,flags)
            (root/'roads.bin').write_bytes(roads)
            records=[(0,10000,0,0x20000000,0),(0,20000,0,0x20000000,1),(0,30000,0,0x20000000,2),(0,40000,0,0x40000000,0)]
            edges=b'REDG'+struct.pack('<IIII',6,1,len(records),20)+struct.pack('<II',0,len(records))
            edges+=b''.join(struct.pack('<IIIII',*row) for row in records)
            (root/'edges.bin').write_bytes(edges)
            result=graph_audit.scan({n:root/n for n in ['roads.bin','strings.bin','edges.bin']},{'A5':True,'A2':False})
            self.assertEqual({'A5','A2'},set(result))
            self.assertEqual(1000,result['A5']['estimatedMeters'])
            self.assertEqual(2000,result['A2']['directedMeters']);self.assertEqual(0,result['A2']['estimatedMeters'])
            reference=graph_audit.scan({n:root/n for n in ['roads.bin','strings.bin','edges.bin']},{'A5':True,'A2':False},reference_estimates=True)
            self.assertEqual(2000,reference['A2']['referenceEstimatedMeters'])
            self.assertEqual(0,reference['A2']['estimatedMeters']);self.assertEqual(0,reference['A2']['unpricedEdges'])
            free=graph_audit.scan({n:root/n for n in ['roads.bin','strings.bin','edges.bin']},{'A5':True,'A2':False},{'A2'})
            self.assertEqual(2000,free['A2']['explicitlyFreeMeters'])
            self.assertEqual(0,free['A2']['estimatedMeters'])
            self.assertEqual(0,free['A5']['explicitlyFreeMeters'])
            # An excluded paid reference must still block an ambiguous free alias.
            strings=b'\0A25;A2\0A2\0N1\0'
            (root/'strings.bin').write_bytes(b'RSTR'+struct.pack('<II',6,len(strings))+strings)
            struct.pack_into('<I',roads,16+36+4,8);struct.pack_into('<I',roads,16+72+4,11)
            (root/'roads.bin').write_bytes(roads)
            ambiguous=graph_audit.scan({n:root/n for n in ['roads.bin','strings.bin','edges.bin']},{'A2':False},{'A25'})
            self.assertEqual(0,ambiguous['A25;A2']['explicitlyFreeMeters'])

    def test_fixed_catalog_has_independent_namespace_and_no_distance_column(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp)
            source=ROOT.parent/'android/native-app/src/main/assets/toll-charges/Portugal.csv'
            result=pack.package(source,root,'toll-charges')
            self.assertEqual('fixed-crossing',result['scheme']);self.assertEqual(34,result['chargeCount'])
            self.assertTrue(result['path'].startswith('/toll-charges/Portugal/'))
            storage=Storage();publisher.publish(storage,'atlas-regions',root,'toll-charges')
            self.assertEqual('toll-charges/Portugal/manifest.json',storage.writes[-1])
            self.assertTrue(all(k.startswith('toll-charges/') for k in storage.writes))
            with self.assertRaises(ValueError): pack.package(source,root,'toll-tariffs')



class DirectedSourceGeometryTests(unittest.TestCase):
    def test_packager_removed_collinear_gate_is_recovered_from_original_path(self):
        builder=module('build-toll-bindings')
        a=(38.,-9.);gate=(38.,-8.9999);b=(38.,-8.9998)
        self.assertEqual([a,gate,b],builder.source_path(a,b,{a:{gate},gate:{b}},2.))
        self.assertIsNone(builder.source_path(b,a,{a:{gate},gate:{b}},2.))

    def test_parallel_road_or_sharp_corner_cannot_certify_a_shortcut(self):
        builder=module('build-toll-bindings')
        a=(38.,-9.);off=(38.0001,-8.9999);b=(38.,-8.9998)
        self.assertIsNone(builder.source_path(a,b,{a:{off},off:{b}},2.))
        self.assertIsNone(builder.source_path(a,b,{(38.0001,-9.):{b}},2.))

    def test_ambiguous_or_backtracking_source_paths_are_rejected(self):
        builder=module('build-toll-bindings')
        a=(38.,-9.);p=(38.,-8.9999);q=(38.000001,-8.9999);b=(38.,-8.9998)
        self.assertIsNone(builder.source_path(a,b,{a:{p,q},p:{b},q:{b}},2.))
        self.assertIsNone(builder.source_path(a,b,{a:{p},p:{(38.,-8.99995)},(38.,-8.99995):{b}},2.))

class ActivatedBindingIntegrityTests(unittest.TestCase):
    def test_a1_matrix_retains_every_attempt_and_refuses_known_source_gaps(self):
        import csv
        audit=json.loads((ROOT.parent/'docs/data/issue-2/a1-network-coverage.json').read_text())
        fixture=ROOT.parent/'android/native-app/src/androidTest/assets/tolls/a1-network-cases.csv'
        with fixture.open() as stream:
            cases={r['id']:r for r in csv.DictReader(stream,delimiter=';')}
        results={r['id']:r for r in audit['results']}
        self.assertEqual(set(results),set(cases));self.assertEqual(234,len(cases))
        self.assertEqual(156,sum(r['class']=='1' for r in cases.values()))
        fares=ROOT.parent/'android/native-app/src/main/assets/toll-fares/Portugal.csv'
        with fares.open() as stream:
            published={(r['entry'],r['exit']):r for r in csv.DictReader((l for l in stream if not l.startswith('#')),delimiter=';') if r['network']=='brisa-published'}
        coimbra=json.loads((ROOT/'toll-binding-config/portugal-coimbra-exterior-reviewed.json').read_text())
        recovered=set()
        for identity,row in cases.items():
            _,_,entry,exit,_,_=identity.split('-');result=results[identity]
            cls='class'+row['class']
            self.assertEqual(float(published[entry,exit][cls]),result['publishedAmount'])
            key=f"{exit}-class-{row['class']}"
            if entry=='0118' and key in coimbra['expectedPrices']:
                from decimal import Decimal
                total=Decimal(published['0118','0119'][cls])+Decimal(published['0119',exit][cls])
                self.assertEqual(Decimal(coimbra['expectedPrices'][key]),total)
                self.assertEqual('exact',row['expectedPricing'])
                self.assertEqual(total,Decimal(row['expectedAmount']))
                self.assertEqual('unreviewed_edge',result['reason'])
                self.assertEqual(set(coimbra['edges']),set(result['blockingEdges']))
                recovered.add(key)
            elif row['expectedPricing']=='exact':
                self.assertEqual(result['publishedAmount'],float(row['expectedAmount']))
                self.assertEqual([],result['blockingEdges'])
            else:
                self.assertEqual('incomplete',row['expectedPricing'])
                self.assertEqual('unreviewed_edge',result['reason'])
                self.assertTrue(result['blockingEdges'])
        self.assertEqual(set(coimbra['expectedPrices']),recovered)
        proof=json.loads((ROOT.parent/'docs/data/issue-2/composed-binding-proof.json').read_text())
        self.assertEqual(proof['bindingsSha256'],audit['finalBindingsSha256'])
        self.assertEqual(proof['stages'][2]['bindingsSha256'],audit['graphBindingsSha256'])

    def test_apk_proof_matches_reviewed_report_and_actual_region_identity(self):
        asset=ROOT/'toll-binding-config/portugal-lisbon-reviewed.csv'
        report=json.loads((ROOT.parent/'docs/data/a5-mainline-binding-audit-20261026.json').read_text())
        seed=ROOT/'toll-binding-config/portugal-a5-reviewed-seed.csv'
        extension=json.loads((ROOT.parent/'docs/data/portugal-lisbon-free-corridors-20261030.json').read_text())
        self.assertEqual(report['sha256'],hashlib.sha256(seed.read_bytes()).hexdigest())
        self.assertEqual(extension['bindingsSha256'],hashlib.sha256(asset.read_bytes()).hexdigest())
        text=asset.read_text()
        self.assertEqual(report['certifiedDirectedEdges'],extension['seedCoveredEdges'])
        self.assertEqual(extension['seedCoveredEdges']+extension['additionalFreeEdges'],sum(x.startswith('coverage;') for x in text.splitlines()))
        seedEdges={int(x.split(';')[1]) for x in seed.read_text().splitlines() if x.startswith('coverage;')}
        allEdges={int(x.split(';')[1]) for x in text.splitlines() if x.startswith('coverage;')}
        self.assertEqual(allEdges-seedEdges,{int(edge) for edge in extension['freeEdgeWitnesses']})
        self.assertEqual([x for x in seed.read_text().splitlines() if x.startswith('crossing;')],
            [x for x in text.splitlines() if x.startswith('crossing;')])
        self.assertEqual(len(report['bindings']),sum(x.startswith('crossing;') for x in text.splitlines()))
        regions=json.loads((ROOT.parent/'android/native-app/src/main/assets/regions.json').read_text())
        region=next(r for r in regions['regions'] if r['id']=='portugal')
        for name,digest in report['graphDigests'].items():
            entry=next(e for e in region['package']['files'] if e['url'].endswith('/mainland/'+name))
            self.assertEqual(entry['sha256'],digest)
            self.assertEqual(extension['graphDigests'][name],digest)
            self.assertIn('# graph.'+name+'='+digest,text)
        self.assertEqual({'brisa:0501'},{b['chargeId'] for b in report['bindings']})
        self.assertEqual({4},{b['graphRoadFlags'] for b in report['bindings']})

    def test_fixed_corridor_extension_preserves_all_existing_evidence(self):
        asset=ROOT.parent/'android/native-app/src/main/assets/toll-bindings/Portugal/mainland.csv'
        seed=ROOT/'toll-binding-config/portugal-lisbon-reviewed.csv'
        report=json.loads((ROOT.parent/'docs/data/issue-2/composed-binding-proof.json').read_text())
        original=json.loads((ROOT.parent/'docs/data/portugal-fixed-binding-audit-20261101.json').read_text())
        self.assertEqual(original['bindingsSha256'], report['stages'][1]['bindingsSha256'])
        # Retain the immutable historical composer report and check the new
        # additive stage independently, including the exact predecessor bytes.
        extension=json.loads((ROOT.parent/'docs/data/issue-2/elvas-terminal-proof.json').read_text())
        self.assertEqual(report['bindingsSha256'],extension['seedSha256'])
        a41=json.loads((ROOT.parent/'docs/data/issue-2/a41-fixed-proof.json').read_text())
        self.assertEqual(extension['bindingsSha256'],a41['seedSha256'])
        oeiras=json.loads((ROOT.parent/'docs/data/issue-2/oeiras-ii-exit-proof.json').read_text())
        self.assertEqual(a41['bindingsSha256'],oeiras['seedSha256'])
        coimbra=json.loads((ROOT/'toll-binding-config/portugal-coimbra-exterior-reviewed.json').read_text())
        self.assertEqual(oeiras['bindingsSha256'],coimbra['seedSha256'])
        self.assertEqual(coimbra['bindingsSha256'],hashlib.sha256(asset.read_bytes()).hexdigest())
        suffix=''.join(f'coverage;{e};;;;;\n' for e in coimbra['edges'])
        text=asset.read_text()
        self.assertTrue(text.endswith(suffix))
        prior_text=text[:-len(suffix)]
        self.assertEqual(coimbra['seedSha256'],hashlib.sha256(prior_text.encode()).hexdigest())
        for key, name in [('reviewSha256','portugal-oeiras-ii-exit.json'),
                          ('sourceSha256','portugal-oeiras-ii-exit.source.json')]:
            self.assertEqual(oeiras[key],hashlib.sha256((ROOT/'toll-binding-config'/name).read_bytes()).hexdigest())
        self.assertEqual({258179637,9588718278},{v['osmNodeId'] for v in oeiras['crossings']})
        self.assertEqual(2,len(oeiras['crossings']))
        self.assertEqual({'brisa:0505'},{v['chargeId'] for v in oeiras['crossings']})
        self.assertEqual([],oeiras['networks'])
        for key, name in [('reviewSha256','portugal-a41-fixed.json'),
                          ('sourceSha256','portugal-a41-fixed.source.json')]:
            self.assertEqual(a41[key],hashlib.sha256((ROOT/'toll-binding-config'/name).read_bytes()).hexdigest())
        self.assertEqual(270,a41['additionalCoveredEdges'])
        self.assertEqual(14,len(a41['crossings']))
        self.assertEqual([],a41['networks'])
        self.assertEqual({f'ascendi:grande-porto:{i:02d}' for i in range(3,10)},
                         {event['chargeId'] for event in a41['crossings']})
        review=ROOT/'toll-binding-config/portugal-elvas-terminal-review.json'
        source=ROOT/'toll-binding-config/portugal-cascais-approaches.source.json'
        self.assertEqual(extension['reviewSha256'],hashlib.sha256(review.read_bytes()).hexdigest())
        self.assertEqual(extension['sourceSha256'],hashlib.sha256(source.read_bytes()).hexdigest())
        additional={int(i) for i in extension['edgeWitnesses']}
        self.assertEqual({303310,373662},additional)
        self.assertEqual(2,extension['additionalCoveredEdges'])
        self.assertEqual([],extension['crossings'])
        self.assertEqual([],extension['networks'])
        tag='# reviewedTerminalSpur.portugal-elvas-terminal-review='+extension['sourceSha256']
        final_lines=prior_text.splitlines(keepends=True)
        oeiras_tag=f"# reviewedCorridor.{oeiras['reviewSha256']}={oeiras['sourceSha256']}\n"
        oeiras_events={str(x['edge']) for x in oeiras['crossings']}
        self.assertEqual(1,final_lines.count(oeiras_tag))
        # A subsequent fixed stage groups the A41 crossing rows before the
        # network again. Move them back to verify the exact A41 predecessor.
        a41_event_edges={str(x['edge']) for x in a41['crossings']}
        oeiras_predecessor=[]
        a41_rows=[]
        for line in final_lines:
            kind, _, edge=line.partition(';')
            edge=edge.split(';',1)[0]
            if line == oeiras_tag or (kind == 'coverage' and edge in oeiras['edgeWitnesses']) or (
                    kind == 'crossing' and edge in oeiras_events):
                continue
            (a41_rows if kind == 'crossing' and edge in a41_event_edges else oeiras_predecessor).append(line)
        final_lines=oeiras_predecessor+a41_rows
        self.assertEqual(oeiras['seedSha256'],hashlib.sha256(''.join(final_lines).encode()).hexdigest())
        a41_edges=set(a41['edgeWitnesses'])
        a41_tag=f"# reviewedCorridor.{a41['reviewSha256']}={a41['sourceSha256']}\n"
        self.assertEqual(1,final_lines.count(a41_tag))
        predecessor_lines=[line for line in final_lines if line != a41_tag and not (
            (line.startswith('coverage;') and line.split(';')[1] in a41_edges) or
            (line.startswith('crossing;') and line.split(';')[1] in a41_event_edges))]
        # The next compiler stage groups prior crossings before the network
        # rows. A42 was the last fixed stage in the historical Elvas asset;
        # restore its original placement to verify the predecessor bytes.
        a42_edges={str(event['edge']) for event in report['stages'][-1]['crossings']}
        tail=[line for line in predecessor_lines if line.startswith('crossing;')
              and line.split(';')[1] in a42_edges]
        self.assertEqual(len(a42_edges),len(tail))
        raw=''.join([line for line in predecessor_lines if line not in tail]+tail)
        self.assertEqual(a41['seedSha256'],hashlib.sha256(raw.encode()).hexdigest())
        self.assertEqual(1,raw.splitlines().count(tag))
        remove={tag,*('coverage;'+str(i)+';;;;;' for i in additional)}
        predecessor=''.join(line for line in raw.splitlines(keepends=True) if line.rstrip('\n') not in remove)
        self.assertEqual(extension['seedSha256'],hashlib.sha256(predecessor.encode()).hexdigest())
        self.assertEqual(report['seedSha256'],hashlib.sha256(seed.read_bytes()).hexdigest())
        lines=raw.splitlines()
        old=seed.read_text().splitlines()
        old_edges={int(s.split(';')[1]) for s in old if s.startswith('coverage;')}
        new_edges={int(s.split(';')[1]) for s in lines if s.startswith('coverage;')}
        self.assertEqual(old_edges|{int(e) for stage in report['stages'] for e in stage.get('edgeWitnesses',stage.get('freeEdgeWitnesses',{}))}|additional,new_edges)
        old_events=[s for s in old if s.startswith('crossing;')]
        self.assertEqual(old_events,[s for s in lines if s.startswith('crossing;')][:len(old_events)])
        self.assertEqual([4,6,44,0,4,37,0,4,6,8,6],[len(s.get('crossings',[])) for s in report['stages']])
        self.assertEqual(1935,report['stages'][2]['additionalCoveredEdges'])
        self.assertEqual(1906,len(report['stages'][2]['networks']))
        self.assertTrue({'entry:brisa-published:0117','exit:brisa-published:0122'} <=
            {v['chargeId'] for v in report['stages'][2]['crossings']})
        self.assertEqual(13,len({v['chargeId'].split(':')[-1] for v in report['stages'][2]['crossings']}))
        self.assertEqual(284,report['stages'][3]['additionalFreeEdges'])
        self.assertEqual(25,report['stages'][4]['additionalCoveredEdges'])
        self.assertEqual({'brisa:0502','brisa:0504'},
            {v['chargeId'] for v in report['stages'][4]['crossings']})
        self.assertEqual([34,114,568,76],
            [stage['additionalCoveredEdges'] for stage in report['stages'][7:]])
        self.assertEqual(12,len({event['chargeId'] for stage in report['stages'][7:]
            for event in stage['crossings']}))
        for previous,stage in zip(report['stages'],report['stages'][1:]):
            self.assertEqual(previous['bindingsSha256'],stage['seedSha256'])
        self.assertEqual({'vialivre:a28:angeiras','vialivre:a28:povoa'}, {e['chargeId'] for e in report['stages'][0]['crossings']})
        self.assertEqual({'ascendi:grande-lisboa:01','ascendi:grande-lisboa:02','ascendi:grande-lisboa:03'},
            {e['chargeId'] for e in report['stages'][1]['crossings']})
        self.assertEqual(report['stages'][0]['bindingsSha256'],report['stages'][1]['seedSha256'])
        self.assertEqual(report['bindingsSha256'],report['stages'][-1]['bindingsSha256'])

class ExplicitFreePolicyTests(unittest.TestCase):
    def test_reference_policy_is_opt_in_and_source_bound(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);source=root/'Testland.csv'
            text=CatalogTests().fixture()+"# referenceEstimate=road-then-country-average\n# referenceSourceRoads=T1\n# freeRoadClasses=T2:5\n# freeRoadClassSource=https://example.test/statute\n"
            source.write_text(text);pack.package(source,root)
            for invalid in [text.replace('referenceSourceRoads=T1','referenceSourceRoads=missing'),text.replace('referenceSourceRoads=T1','referenceSourceRoads=T1,T1'),text.replace('freeRoadClasses=T2:5','freeRoadClasses=T2:4'),text.replace('freeRoadClassSource=https://','freeRoadClassSource=http://')]:
                source.write_text(invalid)
                with self.assertRaises(ValueError):pack.package(source,root)
    def test_declared_free_roads_require_their_own_valid_source(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);source=root/'Testland.csv'
            text=CatalogTests().fixture()+"# freeRoads=T2,T3\n# freeRoadSource=https://example.test/statute\n"
            source.write_text(text);pack.package(source,root)
            for invalid in [text.replace('freeRoadSource=https://','freeRoadSource=http://'),text.replace('freeRoads=T2,T3','freeRoads=T2,T2'),text.replace('freeRoads=T2,T3','freeRoads=')]:
                source.write_text(invalid)
                with self.assertRaises(ValueError): pack.package(source,root)

class OfficialMatrixCellTests(unittest.TestCase):
    def test_approved_2026_pairs_have_their_own_publishable_namespace(self):
        assets=ROOT.parent/'android/native-app/src/main/assets/toll-fares/Portugal.csv'
        audit=json.loads((ROOT.parent/'docs/data/portugal-entry-exit-2026-audit.json').read_text())
        self.assertEqual(hashlib.sha256(assets.read_bytes()).hexdigest(),audit['catalogSha256'])
        self.assertEqual(4220,audit['farePairs']);self.assertEqual(16664,audit['sourceCells'])
        self.assertEqual(4166,audit['publishedFarePairs'])
        self.assertEqual(54,audit['reviewedSectionPairs'])
        self.assertEqual(180,audit['corroboratingClassCells'])
        self.assertEqual({},audit['excludedDomains'])
        self.assertEqual(3600,audit['southCorroboration']['matchedClassCells'])
        self.assertEqual(4,audit['consistentOverlappingPairs'])
        self.assertEqual(896,audit['newPublishedPairs'])
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);manifest=pack.package(assets,root,'toll-fares')
            self.assertEqual('entry-exit',manifest['scheme']);self.assertEqual(4220,manifest['journeyCount'])
            storage=Storage();publisher.publish(storage,'atlas-regions',root,'toll-fares')
            self.assertEqual('toll-fares/Portugal/manifest.json',storage.writes[-1])
            self.assertTrue(all(k.startswith('toll-fares/') for k in storage.writes))
            with self.assertRaises(ValueError):pack.package(assets,root,'toll-tariffs')
            with self.assertRaises(ValueError):pack.package(assets,root,'toll-charges')

    def test_second_country_entry_exit_table_keeps_ids_and_precision_independent(self):
        text='# country=Testland\n# currency=JPY\n# year=2026\n# version=1\n# fractionDigits=0\n# scheme=entry-exit\n# source=https://example.test/prices\nnetwork;entry;exit;class1;class5\nn;a;b;125;271\nn;b;a;198;315\n'
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);source=root/'Testland.csv';source.write_text(text)
            manifest=pack.package(source,root,'toll-fares')
            self.assertEqual('JPY',manifest['currency']);self.assertEqual([1,5],manifest['vehicleClasses'])
            for invalid in [text+'n;a;b;1;2\n',text.replace('125;271',';271'),text+'# status=candidate\n',text.replace('125;271','1.25;271')]:
                source.write_text(invalid)
                with self.assertRaises(ValueError):pack.package(source,root,'toll-fares')

    def test_all_south_cells_require_independent_2026_pdf_corroboration(self):
        import csv
        from decimal import Decimal
        assets=ROOT.parent/'android/native-app/src/main/assets/toll-fares/Portugal.csv'
        rows=csv.DictReader([s for s in assets.read_text().splitlines() if s and not s.startswith('#')],delimiter=';')
        expected={('south',r['entry'],r['exit']):{c:Decimal(r['class'+str(c)]) for c in (1,2,3,4)} for r in rows}
        pdf=ROOT.parent/'docs/data/toll-evidence/Portugal/2026-11-02/brisa-march-2026.pdf'
        # Compare against the full active catalog after selecting the actual
        # source domain. No missing pair or class can be inferred from a road.
        import pymupdf
        cells=[]
        document=pymupdf.open(pdf)
        for page in (document[8],document[9]):
            spans=[{'text':s['text'],'bbox':s['bbox'],'dir':line['dir']} for block in page.get_text('dict')['blocks'] if 'lines' in block for line in block['lines'] for s in line['spans']]
            values,_=self.extractor.extract_page(spans);cells.extend(values)
        keys={(a,b) for a,b,_,_ in cells}
        expected={key:v for key,v in expected.items() if key[1:] in keys}
        result=self.extractor.read_south_corroboration(pdf,expected)
        self.assertEqual(3600,result['matchedClassCells'])
        self.assertEqual(900,result['publishedDirectedPairs'])
        for failure in ('missing','duplicate','price','direction'):
            wrong=list(cells)
            if failure=='missing':wrong.pop()
            elif failure=='duplicate':wrong[-1]=wrong[0]
            elif failure=='price':
                a,b,c,p=wrong[0];wrong[0]=(a,b,c,p+Decimal('.05'))
            else:
                a,b,c,p=wrong[0];wrong[0]=('unpublished',b,c,p)
            with self.subTest(failure=failure),self.assertRaises(ValueError):
                self.extractor.corroborate_south(wrong,expected)
        with tempfile.TemporaryDirectory() as tmp:
            corrupt=Path(tmp)/'changed.pdf';corrupt.write_bytes(pdf.read_bytes()+b'\n')
            with self.assertRaisesRegex(ValueError,'changed'):
                self.extractor.read_south_corroboration(corrupt,expected)

    def setUp(self):
        self.extractor=module('import-brisa-fares')
        self.fixture=json.loads((ROOT/'test-fixtures/brisa-matrix-cells.json').read_text())

    def test_real_source_cell_positions_preserve_classes_direction_and_prefixed_station_ids(self):
        for page in self.fixture['pages']:
            cells,_=self.extractor.extract_page(page['spans'])
            self.assertEqual(page['expected'],[[a,b,c,str(price)] for a,b,c,price in cells])
        self.assertIn(['1011','0112',1,'23.20'],self.fixture['pages'][1]['expected'])
        self.assertIn(['0211','0222',2,'41.65'],self.fixture['pages'][2]['expected'])

    def test_unlocated_or_duplicate_prices_fail_instead_of_using_a_neighboring_cell(self):
        spans=self.fixture['pages'][0]['spans']
        price=next(s for s in spans if self.extractor.PRICE.fullmatch(s['text'].strip()))
        with self.assertRaisesRegex(ValueError,'Duplicate fare cell'):
            self.extractor.extract_page(spans+[price])
        displaced=dict(price,bbox=[price['bbox'][0],5000,price['bbox'][2],5004])
        with self.assertRaisesRegex(ValueError,'outside source cell bounds'):
            self.extractor.extract_page([s for s in spans if s is not price]+[displaced])

    def test_candidate_is_complete_per_class_and_keeps_inconsistent_source_dates_visible(self):
        root=ROOT.parent/'docs/data/toll-candidates'
        csv=(root/'Portugal.csv').read_bytes();report=json.loads((root/'Portugal.audit.json').read_text())
        self.assertEqual(hashlib.sha256(csv).hexdigest(),report['csvSha256'])
        self.assertEqual(4170,report['farePairs'])
        self.assertEqual(['01-01-2025'],report['sourceEffectiveDates']['south'])
        self.assertEqual('candidate-not-active-in-routing',report['status'])
        rows=[r.split(';') for r in csv.decode().splitlines() if r and not r.startswith('#')]
        self.assertEqual(4171,len(rows));self.assertTrue(all(len(r)==7 for r in rows))
        with tempfile.TemporaryDirectory() as temp:
            with self.assertRaises(ValueError): pack.package(root/'Portugal.csv',Path(temp))

if __name__=='__main__': unittest.main()
