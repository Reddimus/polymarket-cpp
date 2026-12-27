# Contributing

Thank you for contributing to **polymarket-cpp**. Read [README.md](README.md) and
[ARCHITECTURE.md](ARCHITECTURE.md) for platform scope, module layering, and runtime invariants.

## Windows 11 and Ubuntu on WSL

Run these commands from the repository root. Each platform needs its own build directory.

### Windows 11 or later (x64)

Install Visual Studio 2022 17.14+ with **Desktop development with C++**, Git, Python 3,
Ninja and CMake 3.31+. From Start, open **x64 Native Tools Command Prompt
for VS 2022** and run `powershell -NoProfile`. Check that `$env:VSCMD_ARG_TGT_ARCH`
prints `x64` and `cl` reports version 19.44 or newer for x64.
If `cmake --version` selects an older bundled copy, put the newer CMake
`bin` directory first on `PATH` in that shell. Set `$env:VCPKG_ROOT` to a
[bootstrapped vcpkg checkout](https://learn.microsoft.com/vcpkg/get_started/get-started).
CMake installs dependencies from `vcpkg.json` on the first configure.

```powershell
cmake -S . -B build-windows -G Ninja -DCMAKE_BUILD_TYPE=Release `
  "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build-windows --parallel 4
ctest --test-dir build-windows --output-on-failure
```

### Ubuntu on WSL 2

Use Ubuntu 24.04 or 26.04 with GCC 13+ and CMake 3.31+. Clone with Linux Git
under `~/src` and run the commands in Ubuntu.
Ubuntu 24.04 ships CMake 3.28, so the commands below install a newer copy with pipx.

```bash
sudo apt update
sudo apt install build-essential git cmake ninja-build pkg-config python3 pipx \
  libcurl4-openssl-dev libssl-dev libwebsockets-dev
. /etc/os-release
if [ "$VERSION_ID" = "24.04" ]; then
  pipx install 'cmake>=3.31'
  export PATH="$HOME/.local/bin:$PATH"
fi
cmake -S . -B build-wsl -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-wsl --parallel 4
ctest --test-dir build-wsl --output-on-failure
```

## Development Workflow

```sh
make build          # Release build
make test           # Catch2 unit tests, corpus replay, SplitMix64 PBT, WS loopback, parse benchmark
make format         # Format C++ sources in place (clang-format 18, tabs, 100 columns)
make lint           # Verify formatting without modifying files
make consumers      # Verify installed find_package, FetchContent, and README C++ examples
make docs           # Build Doxygen 1.18 API reference (zero warnings enforced)
```

Install the local pre-commit formatting hook with `make install-hooks`.

## Code Standards

- **Language & formatting:** C++23, tabs, 100-column limit (`.clang-format`). Prefer explicit local
  types except structured bindings, lambdas, and iterators.
- **No private dependency leaks:** Keep `Glaze`, `Catch2`, and `Google Benchmark` private to
  implementation/test/benchmark targets; `make consumers` verifies none appear in the install prefix.
- **Doxygen hygiene:** Document every new public header, type, member, and function concisely;
  `docs/Doxyfile` sets `WARN_AS_ERROR = FAIL_ON_WARNINGS`.
- **Safe default tests:** Default tests must remain offline using fixtures or loopback HTTP/WebSocket
  servers without credentials and must never place live orders.

## Sanitizers, Static Analysis & Benchmarks

```sh
# ASan + UBSan (halt on first error)
make debug CMAKE_ARGS="-DPOLYMARKET_ENABLE_SANITIZERS=ON"
ASAN_OPTIONS=detect_leaks=1:strict_string_checks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-debug --output-on-failure

# ThreadSanitizer
make debug BUILD_DIR=build-tsan CMAKE_ARGS="-DPOLYMARKET_ENABLE_THREAD_SANITIZER=ON"
ctest --test-dir build-tsan --output-on-failure

# clang-tidy on library targets (.clang-tidy)
make tidy CMAKE_ARGS="-DCMAKE_CXX_COMPILER=clang++-18 -DCMAKE_CXX_FLAGS=-stdlib=libc++"

# Google Benchmark dry-run
make bench
```

## Fuzzing & Property-Based Testing (Issue `#30`)

We evaluated external frameworks (`Google FuzzTest` and `RapidCheck`) against an in-tree setup:

- **`FuzzTest`** requires Abseil, RE2, and protobuf transitive builds, significantly increasing
  clean build times and maintenance surface for a lean financial SDK.
- **`RapidCheck`** has stalled upstream C++23 maintenance and adds another external dependency for
  shrinking generators that are straightforward to express deterministically.
- **Adopted approach:** Opt-in native Clang `libFuzzer` (`-DPOLYMARKET_BUILD_FUZZERS=ON`, default
  `OFF`) sharing stateless parser/crypto/math entrypoints (`tests/fuzz/fuzz_targets.hpp`) with:
  1. Compact binary/JSON/hex seed and malformed regression files committed under
     `tests/fuzz/corpus/` (marked `-text` in `.gitattributes`) and replayed deterministically in
     CTest across GCC, Clang, Apple Clang, and MSVC (`fuzz_corpus_replay_test.cpp`).
  2. Deterministic fixed-seed `SplitMix64` property-based tests (`tests/unit/property_test.cpp`)
     verifying wide-math rounding/overflow invariants, `Decimal`/`uint256_t` round-trips, canonical
     EIP-712 hashing, domain separation, bit sensitivity, and `secp256k1` recovery.

Run the libFuzzer targets locally with LLVM Clang:

```sh
make fuzz CMAKE_ARGS="-DCMAKE_CXX_COMPILER=clang++-19"
mkdir -p build-fuzz/work/{clob_json,eip712_hex,wide_math}
./build-fuzz/tests/fuzz/polymarket_fuzz_clob_json build-fuzz/work/clob_json tests/fuzz/corpus/clob_json -runs=3000
./build-fuzz/tests/fuzz/polymarket_fuzz_eip712_hex build-fuzz/work/eip712_hex tests/fuzz/corpus/eip712_hex -runs=3000
./build-fuzz/tests/fuzz/polymarket_fuzz_wide_math build-fuzz/work/wide_math tests/fuzz/corpus/wide_math -runs=3000
```

## Pull Requests & Releases

Submit focused PRs explaining the problem, behavioral changes, and local verification results.
Update [CHANGELOG.md](CHANGELOG.md) for user-visible changes. Linux, macOS, Windows, sanitizers,
clang-tidy, libFuzzer corpus replay, docs, and Markdown lint checks must pass before merge.

Report security issues via [SECURITY.md](SECURITY.md). Contributions are licensed under the MIT
license in [LICENSE](LICENSE).
