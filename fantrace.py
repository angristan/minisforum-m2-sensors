"""Record and analyse 1 Hz Minisforum M2 hwmon samples. No fan writes."""
import argparse
import csv
import sys
import time
from pathlib import Path
from statistics import median

HEADER = ['elapsed_ms', 'ec_c', 'package_c', 'cpu_rpm', 'aux_rpm']


def load(stream):
    reader = csv.reader(stream)
    if next(reader, None) != HEADER:
        raise ValueError('expected ' + ','.join(HEADER))
    rows = []
    for line, row in enumerate(reader, 2):
        t, ec, package, cpu, aux = map(int, row)
        if t < 0 or (rows and t <= rows[-1][0]) or min(cpu, aux) < 0:
            raise ValueError(f'bad timestamp or tachometer on line {line}')
        rows.append((t, ec, package, cpu, aux))
    if len(rows) < 2:
        raise ValueError('need at least two samples')
    return rows


def measure(rows, index):
    events = []
    spinning_ms = 0
    for a, b in zip(rows, rows[1:]):
        if b[0] - a[0] >= 1500:
            continue
        if a[index] == 0 and b[index] > 0:
            events.append(b)
        if a[index] > 0:
            spinning_ms += b[0] - a[0]
    return events, spinning_ms / 1000


def summary(rows):
    gaps = sum(b[0] - a[0] >= 1500 for a, b in zip(rows, rows[1:]))
    ec = [r[1] for r in rows]
    lines = [f'{len(rows)} samples, {(rows[-1][0]-rows[0][0])/1000:.1f}s, {gaps} gaps',
             f'EC {min(ec)}–{max(ec)}°C, package peak {max(r[2] for r in rows)}°C']
    for index, name in [(3, 'CPU'), (4, 'SSD/RAM')]:
        events, spinning = measure(rows, index)
        speeds = [r[index] for r in rows if r[index] > 0]
        rpm = f'{median(speeds):g} RPM' if speeds else 'n/a'
        lines.append(f'{name}: {len(events)} starts, {spinning:.1f}s spinning, running median {rpm}')
        if events:
            lines.append('  ' + ', '.join(f'{r[0]/1000:.3f}s@{r[1]}°C' for r in events))
    return '\n'.join(lines)


def sources(root):
    chips = list(root.glob('hwmon*/name'))

    def unique(paths, label):
        matches = [p for p in paths if p.read_text().strip() == label]
        if len(matches) != 1:
            raise ValueError(f'expected one {label}, found {len(matches)}')
        return matches[0]

    board = unique(chips, 'minisforum_m2').parent
    cpu = unique(chips, 'coretemp').parent
    package = unique(cpu.glob('temp*_label'), 'Package id 0')
    return (board / 'temp1_input', package.with_name(package.name.replace('_label', '_input')),
            board / 'fan1_input', board / 'fan2_input')


def sample(paths):
    ec, package, cpu, aux = (int(p.read_text()) for p in paths)
    return round(ec / 1000), round(package / 1000), cpu, aux


def record(seconds):
    if seconds < 1:
        raise ValueError('record at least one second')
    paths = sources(Path('/sys/class/hwmon'))
    writer = csv.writer(sys.stdout, lineterminator='\n')
    writer.writerow(HEADER)
    # Include suspend in elapsed time, so a resume cannot hide a long gap.
    start = time.clock_gettime(time.CLOCK_BOOTTIME)
    for i in range(seconds + 1):
        now = time.clock_gettime(time.CLOCK_BOOTTIME)
        writer.writerow([round((now - start) * 1000), *sample(paths)])
        sys.stdout.flush()
        if i < seconds:
            time.sleep(max(0, now + 1 - time.clock_gettime(time.CLOCK_BOOTTIME)))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('record').add_argument('seconds', type=int)
    commands.add_parser('report').add_argument('files', nargs='+', type=Path)
    args = parser.parse_args()
    try:
        if args.command == 'record':
            record(args.seconds)
        else:
            for path in args.files:
                with path.open(newline='') as stream:
                    print(f'{path}:\n{summary(load(stream))}')
    except (ValueError, OSError, csv.Error) as error:
        parser.error(str(error))
