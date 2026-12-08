#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

source "$SCRIPT_DIR/lib/log.sh"

usage() {
    echo "Usage: $0 <build_dir>, configured with --with=coverage: see docs/BUILDING.md"
}

if [ $# -ne 1 ] || [[ "$1" == -* ]]; then
    usage
    exit 1
fi
build_dir="$(cd "$1" && pwd)"

if ! grep -q "^ENABLE_COVERAGE:BOOL=ON" "$build_dir/CMakeCache.txt" 2>/dev/null; then
    error "$build_dir is not configured with --with=coverage"
    exit 1
fi
if ! command -v lcov >/dev/null 2>&1; then
    error "lcov is not installed"
    exit 1
fi

# gcov must come from the compiler's own version: g++-16 -> gcov-16.
compiler=$(sed -n 's/^set(CMAKE_CXX_COMPILER \(.*\))$/\1/p' "$build_dir/toolchain.cmake")
gcov="$(dirname "$compiler")/$(basename "$compiler" | sed 's/g++/gcov/')"
if [ -z "$compiler" ] || [ ! -f "$gcov" ] || [ ! -x "$gcov" ]; then
    error "no $gcov for $compiler"
    exit 1
fi

step "Building"
cmake --build "$build_dir" -j

step "Running the tests"
lcov --quiet --zerocounters --directory "$build_dir"
tests=0
ctest --test-dir "$build_dir" --output-on-failure || tests=$?

step "Collecting"
trace="$build_dir/coverage.info"
lcov --quiet --capture --directory "$build_dir" --gcov-tool "$gcov" --include "$PROJECT_DIR/src/*" \
     --ignore-errors mismatch,inconsistent --output-file "$trace"

step "Line coverage of src/"
awk -v root="$PROJECT_DIR/src/" '
    /^SF:/ { dir = "src/" substr($0, length(root) + 4); sub("/[^/]*$", "", dir) }
    /^LF:/ { found[dir] += substr($0, 4); total_found += substr($0, 4) }
    /^LH:/ { hit[dir] += substr($0, 4); total_hit += substr($0, 4) }
    END {
        for (dir in found) { printf "%-20s %6d / %6d  %5.1f%%\n", dir, hit[dir], found[dir], 100 * hit[dir] / found[dir] | "sort" }
        close("sort")
        printf "%-20s %6d / %6d  %5.1f%%\n", "total", total_hit, total_found, 100 * total_hit / total_found
    }' "$trace"

if [ "$tests" -ne 0 ]; then
    error "ctest failed: the coverage misses what the failing tests did not run"
    exit "$tests"
fi
