#!/usr/bin/env bash
set -euo pipefail

source_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
scratch_dir=$(mktemp -d "${TMPDIR:-/tmp}/polymarket-consumers.XXXXXX")
trap 'rm -rf "$scratch_dir"' EXIT

mkdir "$scratch_dir/readme"
python3 - "$source_dir/README.md" "$scratch_dir/readme" <<'PYCODE'
from pathlib import Path
import sys
for i, block in enumerate(Path(sys.argv[1]).read_text().split("```cpp\n")[1:]):
    Path(sys.argv[2], f"example{i}.cpp").write_text(block.split("```", 1)[0])
PYCODE

cmake -S "$source_dir" -B "$scratch_dir/sdk" -DCMAKE_BUILD_TYPE=Release \
    -DPOLYMARKET_BUILD_TESTS=OFF \
    -DPOLYMARKET_BUILD_EXAMPLES=OFF \
    -DPOLYMARKET_BUILD_APPS=ON \
    -DPOLYMARKET_BUILD_BENCHMARKS=OFF \
    -DPOLYMARKET_BUILD_FUZZERS=OFF \
    -DPOLYMARKET_ENABLE_LTO=OFF "$@"
cmake --build "$scratch_dir/sdk" --parallel 4
cmake --install "$scratch_dir/sdk" --prefix "$scratch_dir/prefix"

# Private and test dependencies must never leak into the installed prefix.
for dependency in glaze catch2 benchmark; do
    test ! -e "$scratch_dir/prefix/include/$dependency"
done
test ! -e "$scratch_dir/prefix/include/secp256k1.h"
test -f "$scratch_dir/prefix/lib/cmake/polymarket/polymarketConfig.cmake"
test -f "$scratch_dir/prefix/share/licenses/polymarket/LICENSE"
test -f "$scratch_dir/prefix/share/licenses/polymarket/glaze-LICENSE"
test -f "$scratch_dir/prefix/share/licenses/polymarket/secp256k1/COPYING"
"$scratch_dir/prefix/bin/polymarket-us-cli" --version | grep -Fq "0.6.0"

# Installed find_package consumer + README C++ examples.
cmake -S "$source_dir/tests/consumer" -B "$scratch_dir/package" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$scratch_dir/prefix${CMAKE_PREFIX_PATH:+;$CMAKE_PREFIX_PATH}" \
    -DREADME_EXAMPLES_DIR="$scratch_dir/readme" "$@"
cmake --build "$scratch_dir/package" --parallel 4
"$scratch_dir/package/consumer"

# FetchContent consumer + README C++ examples.
cmake -S "$source_dir/tests/consumer" -B "$scratch_dir/fetch" \
    -DCMAKE_BUILD_TYPE=Release \
    -DPOLYMARKET_SOURCE_DIR="$source_dir" \
    -DREADME_EXAMPLES_DIR="$scratch_dir/readme" "$@"
cmake --build "$scratch_dir/fetch" --parallel 4
"$scratch_dir/fetch/consumer"

echo 'Installed and FetchContent consumers pass'
