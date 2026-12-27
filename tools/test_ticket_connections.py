import unittest
from decimal import Decimal
from pathlib import Path
from tempfile import TemporaryDirectory
from ticket_connections import plan, analyse, crosswalk, corridor, check_quotes


class ConnectionTests(unittest.TestCase):
    def setUp(self):
        self.config = dict(reviewed=True, classes=[1,2,3,4],network='local',
            publishedLabels={'matrix':{}}, crosschecks=[dict(entry='a',exit='b',
            publishedEntry='01',publishedExit='02',alsoPublished=[['01','03']],
            classes=['1','2','3','4'])])

    def test_scoped_direction_and_shared_station(self):
        with TemporaryDirectory() as tmp:
            b,t = Path(tmp)/'binding',Path(tmp)/'tariff'
            b.write_text('columns\ncrossing;1;10;20;0;1;entry:local:a\n'
                         'crossing;2;30;40;0;1;entry:local:b\n'
                         'crossing;3;50;60;0;1;exit:matrix:04\n')
            t.write_text('columns\n'+''.join(k+';1;2;3;4\n' for k in (
                'local;a;b','matrix;01;02','matrix;01;03','matrix;01;04',
                'matrix;02;04','matrix;03;04','matrix;04;01')))
            result=plan(self.config,b,t)
            self.assertEqual(result['ambiguousPairs'],[['02','04'],['03','04']])
            self.assertEqual(result['probes'],[dict(id='01-04-1-3',start=10,goal=60,endpoints=[1,3],
                expected=['entry:local:a','exit:matrix:04'])])

            original = b.read_text()
            b.write_text('# throughLane.2=local:b;matrix:03\n'+original)
            result=plan(self.config,b,t)
            self.assertEqual(result['ambiguousPairs'],[['02','04']])
            self.assertEqual([p['id'] for p in result['probes']],['01-04-1-3','03-04-2-3'])
            for invalid in ['1=local:b;matrix:03','2=local:b;matrix:01',
                            '2=local:b;matrix:03\n# throughLane.2=local:b;matrix:02']:
                b.write_text('# throughLane.'+invalid+'\n'+original)
                with self.assertRaises(ValueError):
                    plan(self.config,b,t)

    def test_contiguous_directed_intervals(self):
        events=['entry:local:a','exit:matrix:04']
        probes={'case':dict(expected=events,endpoints=[1,3])}
        with TemporaryDirectory() as tmp:
            b=Path(tmp)/'binding'
            for start,net,access,expected in [(0,'matrix',True,True),(1,'matrix',True,False),
                    (0,'other',True,False),(0,'matrix',False,False)]:
                b.write_text('columns\ncrossing;1;10;20;2;10;entry:local:a\n'
                    'crossing;3;20;30;9;10;exit:matrix:04\n'
                    f'network;1;10;20;2;10;local\nnetwork;3;20;30;{start};9;{net}\n')
                result=dict(id='case',events=events,edges=[[1,100],[3,100]],accessComplete=access)
                corridor(b,probes,[result])
                self.assertEqual(result['continuous'],expected)

    def test_observed_parallel_lane_and_zero_offset_exit(self):
        events=['entry:local:a','exit:matrix:04']
        probes={'case':dict(expected=events,endpoints=[1,3])}
        with TemporaryDirectory() as tmp:
            b=Path(tmp)/'binding'
            b.write_text('columns\ncrossing;2;10;20;2;10;entry:local:a\n'
                'crossing;3;30;40;0;10;exit:matrix:04\n'
                'network;2;10;20;2;10;local\nnetwork;4;20;30;0;10;matrix\n')
            result=dict(id='case',events=events,edges=[[2,100],[4,100],[3,100]],accessComplete=True)
            corridor(b,probes,[result])
            self.assertEqual(result['actualEndpoints'],[2,3])
            self.assertTrue(result['continuous'])
            self.assertEqual(result['missingIntervals'],[])
            repeated=dict(id='case',events=events,edges=[[2,100],[2,100],[3,100]],accessComplete=True)
            corridor(b,probes,[repeated])
            self.assertFalse(repeated['continuous'])

    def test_disagreeing_fourth_class(self):
        fares={k:tuple(map(Decimal,'1234')) for k in
               [('local','a','b'),('matrix','01','02'),('matrix','01','03')]}
        fares['matrix','01','03']=tuple(map(Decimal,'1235'))
        with self.assertRaises(ValueError):
            crosswalk(self.config,fares)

    def test_four_class_native_proof(self):
        with TemporaryDirectory() as tmp:
            t=Path(tmp)/'tariff'
            t.write_text('columns\nmatrix;01;02;1.20;2;3;4.05\n')
            row=dict(id='01-02-9-10', continuous=True, gaps=[], classCents=[120,200,300,405])
            audit=dict(publishedNetwork='matrix')
            check_quotes(audit,t,[row])
            self.assertTrue(row['priceVerified'])
            for change in (dict(continuous=False),dict(gaps=[[1,'A 1']]),
                           dict(classCents=[120,200,300,406]),dict(classCents=[120,None,300,405])):
                with self.assertRaises(ValueError):
                    check_quotes(audit,t,[dict(row,**change)])

    def test_intermediate_event_and_repeated_gap(self):
        probes=[dict(id=str(i),expected=['entry','exit']) for i in range(3)]
        rows=[dict(id='0',events=['entry','fixed','exit']),
              dict(id='1',events=['entry','exit'],gaps=[[2,'A'],[2,'A']]),
              dict(id='2',events=['entry','exit'],gaps=[],continuous=False)]
        result=analyse(probes,rows)
        self.assertEqual(result['sharedBlockers'],[(2,1)])
        self.assertEqual(result['counts'],dict(different_events=1,unreviewed=1,network_discontinuity=1))
        with self.assertRaises(ValueError):
            analyse(probes,rows[:2])


if __name__ == '__main__':
    unittest.main()
