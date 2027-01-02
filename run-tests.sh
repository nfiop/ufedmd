#!/usr/bin/env bash
# Build the tests with AddressSanitizer, and run them.
#
#   ./run-tests.sh              run all tests
#   ./run-tests.sh span xor     run only tests with one of these in their name
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")"
BUILD_DIR="build/tests"
LOG="$BUILD_DIR/build.log"

mkdir -p "$BUILD_DIR"
git submodule update --init --recursive

echo "==> Building the tests"
if ! { cmake -S . -B "$BUILD_DIR" -DBUILD_TESTS=ON &&
    cmake --build "$BUILD_DIR" --target ufedmd-tests --parallel "$(nproc)"; } \
    > "$LOG" 2>&1; then
    cat "$LOG"
    echo "Failed to build the tests"
    exit 1
fi

exec "$BUILD_DIR/ufedmd-tests" "$@"
