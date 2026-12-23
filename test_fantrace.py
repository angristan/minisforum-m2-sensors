import subprocess
import sys
import unittest
from pathlib import Path

import fantrace


class Samples(unittest.TestCase):
    def test_three_windows(self):
        for phase, starts, seconds in [('on', 1, 23), ('off', 3, 73), ('restored', 2, 43)]:
            with Path(f'data/turbo-{phase}.csv').open() as f:
                rows = fantrace.load(f)
            events, spinning = fantrace.measure(rows, 3)
            self.assertEqual(len(events), starts)
            self.assertEqual(round(spinning), seconds)
            self.assertEqual(fantrace.measure(rows, 4), ([], 0))

    def test_missing_interval_is_neither_a_start_nor_spinning_time(self):
        rows = [(0, 40, 45, 0, 0), (1500, 40, 42, 1900, 0), (4000, 37, 39, 0, 0)]
        self.assertEqual(fantrace.measure(rows, 3), ([], 0))

    def test_reject_duplicate_time_negative_speed_or_wrong_columns(self):
        from io import StringIO
        header = ','.join(fantrace.HEADER) + '\n'
        for row in ['0,41,43,0,0', '1000,41,43,-1,0', '1000,41,0,0']:
            with self.subTest(row=row), self.assertRaises(ValueError):
                fantrace.load(StringIO(header + '0,40,44,0,0\n' + row))

    def test_report_the_starts_at_the_first_positive_reading(self):
        with Path('data/turbo-off.csv').open() as f:
            report = fantrace.summary(fantrace.load(f))
        self.assertIn('15.000s@40°C, 102.000s@40°C, 206.000s@40°C', report)
        self.assertIn('73.0s', report)

    def test_command(self):
        run = subprocess.run([sys.executable, 'fantrace.py', 'report', 'data/turbo-off.csv'],
                             capture_output=True, text=True, check=True)
        self.assertIn('CPU: 3 starts', run.stdout)

    def test_capture_by_label(self):
        from tempfile import TemporaryDirectory
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            for i, fields in enumerate([{'name': 'coretemp', 'temp3_label': 'Package id 0',
                                         'temp3_input': '43000'},
                                        {'name': 'minisforum_m2', 'temp1_input': '39000',
                                         'fan1_input': '0', 'fan2_input': '0'}]):
                chip = root / f'hwmon{i}'
                chip.mkdir()
                for key, value in fields.items():
                    (chip / key).write_text(value)
            self.assertEqual(fantrace.sample(fantrace.sources(root)), (39, 43, 0, 0))
