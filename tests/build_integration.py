"""Exercise the public CMake target in fresh external consumer projects."""
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]).resolve()
cmake = sys.argv[2]


def run(*args):
    subprocess.run(args, check=True, timeout=120)


with tempfile.TemporaryDirectory(prefix='lmhpp-consumer-') as tmp:
    root = Path(tmp)
    for policy in ('ON', 'OFF', 'unset'):
        project = root / policy
        project.mkdir()
        parent_policy = '' if policy == 'unset' else f'set(BUILD_TESTING {policy} CACHE BOOL "")\n'
        (project / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.19)
project(consumer CXX)
''' + parent_policy + '''set(CMAKE_DISABLE_FIND_PACKAGE_Python3 TRUE)
add_subdirectory("''' + source.as_posix() + '''" lmhpp)
if(LMHPP_BUILD_TESTING OR TARGET qol_tests)
    message(FATAL_ERROR "LMHPP tests leaked into consumer")
endif()
''' + ('''if(DEFINED BUILD_TESTING)
    message(FATAL_ERROR "LMHPP introduced parent test option")
endif()
''' if policy == 'unset' else f'''if(NOT BUILD_TESTING STREQUAL "{policy}")
    message(FATAL_ERROR "LMHPP changed parent test policy")
endif()
''') + '''add_library(consumer SHARED consumer.cpp)
target_link_libraries(consumer PRIVATE lmhpp::lmhpp)
''')
        (project / 'consumer.cpp').write_text('''#include <lmhttpd.hpp>
extern "C" void probe() {
    lmh::Endpoint endpoint("/", [](lmh::Request&) { return lmh::Response::text("ok"); });
    lmh::WebServer server(0);
}
''')
        run(cmake, '-S', str(project), '-B', str(project / 'build'))
        run(cmake, '--build', str(project / 'build'), '--target', 'consumer', '-j2')

    # Explicit opt-in works even when the parent disables its own tests.
    project = root / 'opt-in'
    project.mkdir()
    (project / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.19)
project(consumer CXX)
set(BUILD_TESTING OFF CACHE BOOL "")
set(LMHPP_BUILD_TESTING ON CACHE BOOL "")
add_subdirectory("''' + source.as_posix() + '''" lmhpp)
if(NOT TARGET qol_tests OR BUILD_TESTING)
    message(FATAL_ERROR "Explicit test opt-in failed")
endif()
''')
    run(cmake, '-S', str(project), '-B', str(project / 'build'))
print('PASS: shared linking, independent parent policies, no Python dependency, explicit opt-in')
