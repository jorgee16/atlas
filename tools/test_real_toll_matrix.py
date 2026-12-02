import copy
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location('matrix', Path(__file__).with_name('verify-real-toll-matrix.py'))
matrix = importlib.util.module_from_spec(spec)
spec.loader.exec_module(matrix)


class MatrixContractTests(unittest.TestCase):
    def case(self, expected='exact'):
        after = dict(points=[[40., -8.]], edgeIndexes=[1], maneuvers=[], distanceMeters=100.,
                     durationSeconds=10., visualProtectedPoints=[], tollPricing='exact', tollAmount=1.6,
                     hasTolls=True, tollFreeVerified=False, tollPricingReason='')
        return dict(id='contract', expectedPricing=expected, expectedAmount=1.6,
                    applied=True, before=copy.deepcopy(after), after=after)

    def test_exact_quote_cannot_change_navigation_or_amount(self):
        self.assertEqual('confirmed', matrix.check_case(self.case()))
        for field in matrix.NAV_FIELDS:
            case = self.case()
            case['after'][field] = None
            with self.subTest(field=field), self.assertRaises(ValueError):
                matrix.check_case(case)
        for amount in (0, 1.59, None):
            case = self.case()
            case['after']['tollAmount'] = amount
            with self.subTest(amount=amount), self.assertRaises(ValueError):
                matrix.check_case(case)

    def test_incomplete_mapping_cannot_be_promoted_or_become_zero(self):
        case = self.case('incomplete')
        case['applied'] = False
        case['after'].update(tollPricing='estimate', tollPricingReason='unreviewed_edge')
        self.assertEqual('estimated', matrix.check_case(case))
        for update in (dict(tollAmount=0), dict(tollPricing='exact'), dict(tollFreeVerified=True),
                       dict(tollPricingReason='missing_fare')):
            wrong = copy.deepcopy(case)
            wrong['after'].update(update)
            with self.subTest(update=update), self.assertRaises(ValueError):
                matrix.check_case(wrong)

    def test_free_requires_explicit_proof_and_unavailable_requires_null(self):
        case = self.case('none')
        case['applied'] = False
        case['after'].update(tollPricing='none', tollAmount=0, hasTolls=False, tollFreeVerified=True)
        self.assertEqual('verifiedFree', matrix.check_case(case))
        case['after']['tollFreeVerified'] = False
        with self.assertRaises(ValueError): matrix.check_case(case)
        case = self.case('unavailable')
        case['applied'] = False
        case['after'].update(tollPricing='unavailable', tollAmount=None)
        self.assertEqual('unavailable', matrix.check_case(case))
        case['after']['tollAmount'] = 0
        with self.assertRaises(ValueError): matrix.check_case(case)


if __name__ == '__main__':
    unittest.main()
