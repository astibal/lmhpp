"""Report executable-line coverage of the new Request/Response API only."""
import pathlib
import sys

source = pathlib.Path(sys.argv[1]).read_text().splitlines()
coverage = pathlib.Path(sys.argv[2]).read_text().splitlines()
start_request = next(i for i, line in enumerate(source, 1) if "namespace detail {" in line)
end_request = next(i for i, line in enumerate(source, 1) if "inline bool request_method_accepts_body" in line)
start_response = next(i for i, line in enumerate(source, 1) if "class Response {" in line)
end_response = next(i for i, line in enumerate(source, 1) if "class DynamicController:" in line)
executed = 0
total = 0
missing = []

for line in coverage:
    fields = line.split(":", 2)

    if len(fields) != 3 or not fields[1].strip().isdigit():
        continue

    count, number = fields[0].strip(), int(fields[1])
    in_scope = start_request <= number < end_request or start_response <= number < end_response

    if not in_scope or count == "-":
        continue

    total += 1

    if count.rstrip("*").isdigit() and int(count.rstrip("*")) > 0:
        executed += 1
    else:
        missing.append(number)

percent = 100 * executed / total if total else 0
print(f"QOL executable-line coverage: {executed}/{total} = {percent:.2f}%")

if missing:
    print("Uncovered lines:", missing)

if percent <= 93:
    sys.exit("FAIL: QOL coverage must exceed 93%")

print("PASS coverage/qol")
