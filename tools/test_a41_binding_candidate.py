import csv
import importlib.util
import json
from pathlib import Path
import unittest

ROOT=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location("a41",ROOT/"tools/prepare-a41-binding-candidate.py")
a41=importlib.util.module_from_spec(spec);spec.loader.exec_module(a41)


class CandidateTests(unittest.TestCase):
    def test_retained_census_and_official_prices(self):
        config=json.loads((a41.CONFIG/"portugal-a41-device-candidates.json").read_text())
        source=a41.CONFIG/"portugal-cascais-approaches.source.json"
        self.assertEqual(config["candidateCensusSha256"],a41.sha(source))
        census=json.loads(source.read_text())
        tariffs={r["charge"]:r for r in csv.DictReader(
            (l for l in (a41.ASSETS/"toll-charges/Portugal.csv").read_text().splitlines() if not l.startswith("#")),delimiter=";")}
        self.assertEqual(735,len(a41.check_identities(config,census,tariffs)))
        config["stations"][5]["prices"][0]=.35 # stale OSM Alfena Este amount
        with self.assertRaises(ValueError):a41.check_identities(config,census,tariffs)

    def test_retained_snapshot_reproduces_directional_identity(self):
        config=json.loads((a41.CONFIG/"portugal-a41-device-candidates.json").read_text())
        review=json.loads((a41.CONFIG/"portugal-a41-fixed.json").read_text())
        ways,coordinates,gates,_=a41.retained_capture()
        chosen,nodes,identities,measurements=a41.directed_witness(config,ways,coordinates,gates)
        self.assertEqual(set(review["wayIds"]),{w["id"] for w in chosen})
        self.assertEqual(review["chargePoints"],{str(x["osmNode"]):x["chargeId"] for x in identities})
        self.assertEqual(12,len(measurements))

    def test_directed_path_never_uses_reverse_or_long_detour(self):
        graph={1:[(2,100,10)],2:[(3,200,11)],3:[(4,10000,12)]}
        self.assertEqual((300,{10,11}),a41.mainline_path(graph,1,3))
        self.assertIsNone(a41.mainline_path(graph,3,1))
        self.assertIsNone(a41.mainline_path(graph,1,4))
        self.assertIsNone(a41.mainline_path(graph,1,3,299))


class GraphWitnessTests(unittest.TestCase):
    def test_candidate_edges_match_persisted_json_without_accepting_drift(self):
        crossings=[dict(edge=7, osmNodeId=8, chargeId="fixture:1", offsetMeters=3.0)]
        candidate=dict(crossings=crossings, edgeWitnesses={7: {}, 10: {}})
        shipped=json.loads(json.dumps(candidate))
        self.assertTrue(a41.same_graph_bindings(candidate, shipped))
        missing_edge=dict(candidate, edgeWitnesses={7: {}})
        self.assertFalse(a41.same_graph_bindings(missing_edge, shipped))
        moved_crossing=dict(candidate, crossings=[dict(crossings[0], offsetMeters=3.1)])
        self.assertFalse(a41.same_graph_bindings(moved_crossing, shipped))

    def test_exact_coordinate_and_direction_endpoint_rule(self):
        spec=importlib.util.spec_from_file_location("geometry",ROOT/"tools/audit-national-collection-geometry.py")
        geometry=importlib.util.module_from_spec(spec);spec.loader.exec_module(geometry)
        self.assertNotEqual(geometry.key(41.2,-8.6),geometry.key(41.2,-8.6001))
        self.assertEqual([(10,"start",None),(12,"interior",1),(11,"end",None)],
            geometry.endpoint_matches({1:[10],2:[11]},1,2,[(10,0),(12,1),(11,2)],False,3))
        self.assertEqual([(10,"start",None),(12,"interior",2),(11,"end",None)],
            geometry.endpoint_matches({1:[10],2:[11]},1,2,[(12,0)],True,3))


if __name__=="__main__":unittest.main()
