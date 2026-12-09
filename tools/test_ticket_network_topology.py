import importlib.util
from pathlib import Path
import unittest
from ticket_network_topology import classify, proposed_role

ROOT=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location("batch",ROOT/"compile-national-ticket-bindings.py")
batch=importlib.util.module_from_spec(spec);spec.loader.exec_module(batch)


class TopologyTests(unittest.TestCase):
    def setUp(self):
        self.edges=[(0,0,1),(1,1,2),(2,2,3),(3,3,4),(4,4,0)]
        self.gates={0:["entry:brisa:0117"],3:["exit:brisa:0122"]}

    def test_entire_interior_derived_from_two_boundaries(self):
        d,l,closed,_,_=classify(5,lambda:iter(self.edges),self.gates,set())
        self.assertEqual({d.root(1):"brisa"},closed)
        self.assertEqual(d.root(1),d.root(3))
        self.assertNotEqual(d.root(0),d.root(1))
        self.assertEqual({d.root(1),d.root(0)},set(l))

    def test_unmapped_ramp_is_a_leak_not_a_free_connection(self):
        edges=self.edges+[(5,2,0)]
        d,l,closed,_,_=classify(5,lambda:iter(edges),self.gates,set())
        self.assertFalse(closed)
        self.assertEqual({"outside","brisa"},l[d.root(2)])

    def test_unknown_gate_blocks_closure_but_exposes_role_hypothesis(self):
        edges=self.edges+[(5,0,2)]
        d,l,closed,taint,_=classify(5,lambda:iter(edges),self.gates,{5})
        self.assertFalse(closed)
        self.assertIn(5,taint[d.root(2)])
        self.assertEqual("entry",proposed_role(d,l,0,2,"brisa"))
        self.assertIsNone(proposed_role(d,l,0,2,"other"))

    def test_two_networks_never_merge_as_one(self):
        gates={**self.gates,1:["entry:other:123"]}
        d,l,closed,_,_=classify(5,lambda:iter(self.edges),gates,set())
        self.assertFalse(closed)

    def test_fixed_crossing_not_inferred_to_be_ticket_boundary(self):
        gates={**self.gates,1:["brisa:0501"]}
        _,_,closed,_,_=classify(5,lambda:iter(self.edges),gates,set())
        self.assertFalse(closed)

    def test_open_network_without_exit_is_not_certified(self):
        _,_,closed,_,_=classify(5,lambda:iter(self.edges[:-1]),{0:self.gates[0]},set())
        self.assertFalse(closed)

    def test_disconnected_local_roads_are_not_classified_free(self):
        d,l,closed,_,_=classify(7,lambda:iter(self.edges+[(6,5,6)]),self.gates,set())
        self.assertNotIn(d.root(5),closed)
        self.assertNotIn(d.root(5),l)

    def test_official_device_rows_preserve_codes_and_missing_coordinates(self):
        d=batch.parse_device_row("0112105 A1 Entrada 274.920 536.333 4.530.789".split(),"Brisa",1)
        self.assertEqual(("0112","entry",[536333,4530789]),(d["code"],d["role"],d["projected"]))
        self.assertIsNone(batch.parse_device_row("1719101 3/3 Saída 78183".split(),"Brisal",1)["projected"])
        self.assertIsNone(batch.parse_device_row("0131101 A1 Entrada 20.950 0 0".split(),"Brisa",4)["projected"])
        with self.assertRaises(ValueError):batch.parse_device_row("0112105 A1 unknown 12".split(),"Brisa",1)


if __name__=="__main__":unittest.main()
