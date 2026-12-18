import runpy
import tempfile
import unittest
from pathlib import Path

module = runpy.run_path(str(Path(__file__).with_name('audit-ticket-connectivity.py')))


class TicketConnectivity(unittest.TestCase):
    def matrix(self, spans, fares='n;a;b;1;2;3;4'):
        with tempfile.TemporaryDirectory() as root:
            data = Path(root) / 'bindings'
            table = Path(root) / 'fares'
            data.write_text('header\ncrossing;1;1;2;0;10;entry:n:a\n'
                            'crossing;2;2;3;9;10;exit:n:b\n' + spans)
            table.write_text('header\n' + fares)
            return list(module['audit'](data, table))

    def test_direction(self):
        rows = self.matrix('network;1;1;2;0;10;n\nnetwork;2;2;3;0;9;n',
                           'n;a;b;1;2;3;4\nn;b;a;1;2;3;4')
        self.assertEqual([r['status'] for r in rows], ['candidate', 'missing_entry_exit'])

    def test_network_separation_and_gap(self):
        for suffix in ('network;2;2;3;0;9;other', 'network;2;2;3;1;9;n'):
            self.assertEqual(self.matrix('network;1;1;2;0;10;n\n'+suffix)[0]['status'],
                             'no_continuous_span')

    def test_classes_and_duplicates(self):
        for fare in ('n;a;b;1;2;3;', 'n;a;b;1;2;3;4\nn;a;b;1;2;3;4'):
            with self.assertRaises(ValueError):
                self.matrix('', fare)

    def test_same_station_counted_once(self):
        rows = self.matrix('', 'n;x;x;1;2;3;4')
        impact = module['blockers'](rows)[0]
        self.assertEqual((impact['affected'],impact['soleStation']), (1,1))

    def test_equal_totals_cannot_mask_lost_pair(self):
        a,b = self.matrix('network;1;1;2;0;10;n\nnetwork;2;2;3;0;9;n',
                          'n;a;b;1;2;3;4\nn;b;a;1;2;3;4')
        swapped = [dict(a,status=b['status']),dict(b,status=a['status'])]
        self.assertEqual(len(list(module['regressions']([a,b],swapped))),1)
        self.assertEqual(len(list(module['regressions']([a,b],[a]))),1)


if __name__ == '__main__':
    unittest.main()
