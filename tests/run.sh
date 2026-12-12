#!/usr/bin/env bash
set -euo pipefail
suite=all
section=all
build_dir=build-qol
sanitizer=none
while (($#)); do
    case "$1" in
        --suite) suite=$2; shift 2 ;;
        --section) section=$2; shift 2 ;;
        --sanitizer) sanitizer=$2; shift 2 ;;
        --build-dir) build_dir=$2; shift 2 ;;
        *) echo "Usage: $0 [--suite all|unit|http] [--section all|response|request|security|guards|exhaustion|listener|contract|matrix|examples|faults|endpoint|build|suspend|deferred] [--build-dir DIR] [--sanitizer none|address]" >&2; exit 2 ;;
    esac
done
case "$suite" in all) suite='(unit|http)' ;; unit|http) ;; *) exit 2 ;; esac
case "$section" in all) section='(response|request|security|guards|exhaustion|listener|contract|matrix|examples|faults|endpoint|build|suspend|deferred)' ;; response|request|security|guards|exhaustion|listener|contract|matrix|examples|faults|endpoint|build|suspend|deferred) ;; *) exit 2 ;; esac
flags='--coverage -fprofile-update=atomic -Wall -Wextra -Wpedantic'
case "$sanitizer" in
    none) ;;
    address) flags+=' -fsanitize=address,undefined -fno-omit-frame-pointer' ;;
    *) exit 2 ;;
esac
cmake -S "$(dirname "$0")/.." -B "$build_dir" -DBUILD_TESTING=ON -DLMHPP_BUILD_TESTING=ON -DLMHPP_BUILD_RECIPES=ON \
    -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS="$flags"
cmake --build "$build_dir" -j2
# Clear all counters, including examples and matrix fixtures, for reproducible coverage.
find "$build_dir" -name '*.gcda' -delete
exclude=()
if [[ "$sanitizer" == address ]]; then
    if [[ "$section" == exhaustion ]]; then
        echo "FD exhaustion requires --sanitizer none; ASan needs spare descriptors." >&2
        exit 2
    fi
    echo "ASan: http.exhaustion is explicitly excluded; run it separately without sanitizers."
    exclude=(-E '^http\.exhaustion$')
fi
ctest "${exclude[@]}" --test-dir "$build_dir" --output-on-failure --no-tests=error -R "^${suite}\\.${section}(\\..*)?$"
if [[ "$suite" == '(unit|http)' && "$section" == '(response|request|security|guards|exhaustion|listener|contract|matrix|examples|faults|endpoint|build|suspend|deferred)' ]]; then
    (
        cd "$build_dir"
        gcov -b -c CMakeFiles/qol_tests.dir/tests/qol.cpp.gcno > coverage-summary.txt
    )
    python3 "$(dirname "$0")/coverage.py" "$(dirname "$0")/../include/lmhttpd.hpp" \
        "$build_dir/lmhttpd.hpp.gcov"
fi
if [[ "$section" == '(response|request|security|guards|exhaustion|listener|contract|matrix|examples|faults|endpoint|build|suspend|deferred)' || "$section" == 'security' ]] && [[ "$suite" != 'unit' ]]; then
    (
        cd "$build_dir"
        gcov -b -c CMakeFiles/security_tests.dir/tests/security.cpp.gcno > security-coverage-summary.txt
    )
    python3 "$(dirname "$0")/security_coverage.py" "$(dirname "$0")/../include/lmhttpd.hpp" \
        "$build_dir/lmhttpd.hpp.gcov"
fi
if [[ "$section" == '(response|request|security|guards|exhaustion|listener|contract|matrix|examples|faults|endpoint|build|suspend|deferred)' ]] && [[ "$suite" != 'unit' ]]; then
    (
        cd "$build_dir"
        gcov -b -c CMakeFiles/lmhpp.dir/src/request_guards.cpp.gcno > guards-coverage-summary.txt
    )
    python3 "$(dirname "$0")/guards_coverage.py" "$(dirname "$0")/../src/request_guards.cpp" \
        "$build_dir/request_guards.cpp.gcov"
fi

if [[ "$suite" == '(unit|http)' && "$section" == *'|'* && "$sanitizer" == none ]]; then
    python3 "$(dirname "$0")/full_coverage.py" "$build_dir"
fi
