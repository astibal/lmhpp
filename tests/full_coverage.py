"""Merge gcov JSON across all executables; measure only LMHPP production sources."""
import gzip
import json
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parent.parent
build = Path(sys.argv[1]).resolve()
lines = {}
with tempfile.TemporaryDirectory() as directory:
    for notes in sorted(build.rglob('*.gcno')):
        if not notes.with_suffix('.gcda').exists():
            continue
        subprocess.run(['gcov', '--json-format', str(notes)], cwd=directory,
                       check=True, stdout=subprocess.DEVNULL)
        for archive in Path(directory).glob('*.gcov.json.gz'):
            with gzip.open(archive, 'rt') as stream:
                data = json.load(stream)
            for source in data['files']:
                path = Path(source['file'])
                if not path.is_absolute():
                    path = Path(data['current_working_directory']) / path
                path = path.resolve()
                if not (path.is_relative_to(root / 'include') or path.is_relative_to(root / 'src')):
                    continue
                counts = lines.setdefault(str(path.relative_to(root)), {})
                for line in source['lines']:
                    number = line['line_number']
                    counts[number] = counts.get(number, 0) + line['count']
            archive.unlink()

report = {}
for source, counts in sorted(lines.items()):
    if not counts:
        continue
    hit = sum(count > 0 for count in counts.values())
    missing = [line for line, count in sorted(counts.items()) if count == 0]
    report[source] = {'hit': hit, 'total': len(counts), 'percent': 100 * hit / len(counts), 'uncovered': missing}
    print(f'{source}: {hit}/{len(counts)} = {100 * hit / len(counts):.2f}%; uncovered={missing}')

(build / 'production-coverage.json').write_text(json.dumps(report, indent=2) + '\n')
if not report or any(row['percent'] <= 93 for row in report.values()):
    raise SystemExit('FAIL production executable-line coverage must exceed 93% for each source')
print('PASS coverage/production (line coverage, not branch coverage)')
