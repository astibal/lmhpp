"""Coverage of the security additions, excluding pre-existing daemon logic."""
import pathlib
import sys

source = pathlib.Path(sys.argv[1]).read_text().splitlines()
covered = set()
executable = set()
selected = set()
in_helper = False

for number, line in enumerate(source, 1):
    if "bool set_idle_timeout(" in line or "std::vector<MHD_OptionItem> security_options()" in line:
        in_helper = True

    if "// Repeated fields" in line or "/** List of controllers" in line:
        in_helper = False

    startup_line = any(text in line for text in (
        "const auto hardening = security_options();", "MHD_OPTION_ARRAY, hardening.data()",
        "if(!daemon_) return false;", "daemon_ = nullptr;",
    ))

    if in_helper or startup_line:
        selected.add(number)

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
print(f"Security executable-line coverage: {len(covered)}/{len(executable)} = {percent:.2f}%")

if executable - covered:
    print("Uncovered:", sorted(executable - covered))

if percent <= 93:
    sys.exit("FAIL: security coverage must exceed 93%")

print("PASS coverage/security")
