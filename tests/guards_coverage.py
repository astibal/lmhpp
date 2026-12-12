"""Coverage of the RequestGuards implementation, excluding existing daemon logic."""
import pathlib
import sys

source = pathlib.Path(sys.argv[1]).read_text().splitlines()
covered = set()
executable = set()
selected = set(range(1, len(source) + 1))

for filename in sys.argv[2:]:
    for line in pathlib.Path(filename).read_text().splitlines():
        fields = line.split(":", 2)

        if len(fields) != 3 or not fields[1].strip().isdigit():
            continue

        count, number = fields[0].strip(), int(fields[1])

        if number not in selected or count == "-":
            continue

        executable.add(number)

        if count.rstrip("*").isdigit() and int(count.rstrip("*")) > 0:
            covered.add(number)

percent = 100 * len(covered) / len(executable) if executable else 0
print(f"RequestGuards executable-line coverage: {len(covered)}/{len(executable)} = {percent:.2f}%")

if executable - covered:
    print("Uncovered:", sorted(executable - covered))

if percent <= 93:
    sys.exit("FAIL: RequestGuards coverage must exceed 93%")

print("PASS coverage/guards")
