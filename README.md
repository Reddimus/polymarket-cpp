# polymarket-cpp

[![Sponsor](https://img.shields.io/badge/Sponsor-GitHub%20Sponsors-ea4aaa?logo=githubsponsors&logoColor=white)](https://github.com/sponsors/Reddimus)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C?logo=cplusplus&logoColor=white)](https://en.cppreference.com/w/cpp/23)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](https://github.com/Reddimus/polymarket-cpp/blob/main/LICENSE)

A standalone, zero-overhead **C++23 SDK and terminal explorer** for Polymarket prediction markets.
It gives developers and researchers type-safe access to live market prices, orderbooks, historical
trades, account portfolios, real-time WebSocket feeds, and cryptographic order signing across both
**Polymarket US** and **Polymarket International** (CLOB V2, Exchange V3, Gamma, and Data API v2).

![Polymarket US CLI terminal demo](docs/assets/demo.gif)

---

## Plain-English Overview

Prediction markets let participants trade shares priced between `$0.00` and `$1.00` representing the
probability of real-world outcomes. **polymarket-cpp** lets you:

- **Explore live markets from the terminal in one command** — no API keys or wallet required.
- **Query market discovery & analytics** via typed C++ clients for **Gamma** (events, markets,
  series, tags, sports, search) and **Data API v2** (positions, trades, activity, holders, open
  interest, live volume, leaderboards).
- **Stream real-time orderbooks and trades** over bounded, exception-safe WebSocket connections.
- **Sign and manage orders safely** with checked fixed-point decimal math (`Decimal`), full 256-bit
  token/position IDs (`uint256_t`), EIP-712 Exchange V1/V2/V3 + Solady `Poly1271` signatures, and
  Ed25519 authentication for Polymarket US.

### Polymarket US vs. International Platforms

Polymarket operates two distinct platforms with separate hosts, credentials, and eligibility rules.
This SDK keeps them cleanly separated in dedicated namespaces:

| Feature | Polymarket US (`polymarket::us`) | Polymarket International (`clob`, `gamma`, `data`) |
| --- | --- | --- |
| **Eligibility** | Regulated US venue | International venue (subject to geoblocking) |
| **Hosts** | `gateway.polymarket.us` (public), `api.polymarket.us` (authed) | `clob.polymarket.com`, `gamma-api.polymarket.com`, `data-api.polymarket.com/v2` |
| **Authentication** | Ed25519 API key + base64 secret (`X-PM-*` headers) | L1 EIP-712 wallet auth + L2 HMAC-SHA256 (`POLY_*` headers) |
| **Order Signing** | Server-side REST JSON (`OrderRequest`) | On-chain EIP-712 (`OrderV2`, Exchange V2 & V3, `Poly1271`, legacy V1) |
| **WebSockets** | `polymarket::us::ws::Subscriber` | `polymarket::clob::WebSocketClient` (`/ws/market`, `/ws/user`) |
| **Documentation** | [docs.polymarket.us](https://docs.polymarket.us/) | [docs.polymarket.com](https://docs.polymarket.com/) |

---

## 1-Command Terminal Quickstart (No Credentials Required)

After building (or installing via Homebrew), inspect live public Polymarket US markets directly:

```sh
./build/apps/polymarket-us-cli --public-health --pretty
./build/apps/polymarket-us-cli --public-markets 5 --pretty
```

Pass `--help` to view all public explorer commands and the authenticated JSON stdin/stdout protocol
documented in [docs/authentication.md](docs/authentication.md).
The US SDK and CLI accept `get_account` as an alias for `get_balance`. Both return the
[account balances](https://docs.polymarket.us/api-reference/account/get-account-balances) response.

---

## Architecture & Order Pipeline

![polymarket-cpp architecture](docs/assets/architecture.svg)

```mermaid
flowchart LR
    UserApp["Application / CLI"] --> US["polymarket::us (Ed25519)"]
    UserApp --> CLOB["polymarket::clob (V2 / V3)"]
    UserApp --> Gamma["polymarket::gamma"]
    UserApp --> Data["polymarket::data (v2)"]
    US --> HTTP["polymarket_http (HTTP/2 keep-alive)"]
    CLOB --> HTTP
    Gamma --> HTTP
    Data --> HTTP
    US --> Crypto["polymarket_crypto (secp256k1 / Ed25519 / EIP-712)"]
    CLOB --> Crypto
    HTTP --> Core["polymarket_core -> polymarket_hash"]
    Crypto --> Core
```

![CLOB V2 and Exchange V3 order pipeline](docs/assets/order-flow.svg)

See [ARCHITECTURE.md](ARCHITECTURE.md) for module layering, thread-safety contracts, and WebSocket
runtime invariants.

---

## C++ Quickstart Examples

### Public Market Discovery (Polymarket US, Gamma, and Data API v2)

```cpp
#include <iostream>
#include <polymarket/data/client.hpp>
#include <polymarket/gamma/client.hpp>
#include <polymarket/us/client.hpp>

int main() {
    polymarket::us::Client us_client;
    const polymarket::Result<std::vector<polymarket::us::Market>> us_markets =
        us_client.get_markets_typed({.active = true, .closed = false, .limit = 3});
    if (!us_markets) {
        std::cerr << us_markets.error().message() << '\n';
        return 1;
    }
    for (const polymarket::us::Market& market : *us_markets) {
        std::cout << "[US] " << market.slug << " — " << market.question << '\n';
    }

    polymarket::gamma::Client gamma;
    if (const polymarket::Result<std::vector<polymarket::gamma::Event>> events =
            gamma.events({.active = true, .limit = 2})) {
        for (const polymarket::gamma::Event& ev : *events) {
            std::cout << "[Gamma] " << ev.slug << ": " << ev.title << '\n';
        }
    }

    polymarket::data::Client data;
    if (const polymarket::Result<polymarket::data::HealthStatus> status = data.health()) {
        std::cout << "[Data v2] lag=" << status->lag_seconds << "s\n";
    }
    return 0;
}
```

### Offline CLOB V2 / Exchange V3 Order Construction & EIP-712 Hashing

```cpp
#include <iostream>
#include <polymarket/clob/order_builder.hpp>
#include <polymarket/crypto/eip712.hpp>

int main() {
    const polymarket::Address wallet =
        polymarket::Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266");
    polymarket::clob::LimitOrderBuilder builder = polymarket::clob::LimitOrderBuilder::create(
        wallet, wallet, polymarket::crypto::SignatureType::EOA,
        polymarket::clob::TickSize::Hundredth, 0, false);

    builder.position_id(polymarket::uint256_t::from_uint64(1001))
        .side(polymarket::crypto::Side::Buy)
        .defer_exec(true);
    builder.price(polymarket::Decimal("0.45")).size(polymarket::Decimal("20"));

    const polymarket::Result<polymarket::clob::SignableOrderV2> signable = builder.build_v2();
    if (!signable) {
        std::cerr << signable.error().message() << '\n';
        return 1;
    }
    const polymarket::crypto::Keccak256Hash digest =
        signable->order.type_hash(false, polymarket::crypto::chains::POLYGON, true);
    std::cout << "Exchange V3 EIP-712 digest: " << polymarket::crypto::hash_to_hex(digest) << '\n';
    return 0;
}
```

---

## Installation & Integration

### CMake `FetchContent`

```cmake
include(FetchContent)
FetchContent_Declare(polymarket_cpp
    GIT_REPOSITORY https://github.com/Reddimus/polymarket-cpp.git
    GIT_TAG v0.6.1)
FetchContent_MakeAvailable(polymarket_cpp)
target_link_libraries(your_target PRIVATE polymarket::polymarket)
```

### Installed Package (`find_package`)

```cmake
find_package(polymarket 0.6.1 CONFIG REQUIRED)
target_link_libraries(your_target PRIVATE polymarket::polymarket)
```

When embedded via `FetchContent`, tests, examples, apps, benchmarks, fuzzers, and LTO default to
`OFF`, and parent compiler flags are preserved. Private JSON (`Glaze 9.1.0`) and test headers are
never exported into the install prefix; the bundled `libsecp256k1 0.8.0` static archive and third-party
licenses are installed cleanly alongside the SDK.

### Homebrew & vcpkg

- **Homebrew (macOS)** installs `polymarket-us-cli` and the CMake SDK headers and libraries.

  ```sh
  brew tap reddimus/polymarket-cpp https://github.com/Reddimus/polymarket-cpp.git
  brew install polymarket-cpp
  ```

  If Homebrew asks for trust, review
  [the formula](https://github.com/Reddimus/polymarket-cpp/blob/main/Formula/polymarket-cpp.rb), run
  `brew trust --formula reddimus/polymarket-cpp/polymarket-cpp`, then retry the install.

- **vcpkg:** Root `vcpkg.json` and the port overlay under `ports/polymarket-cpp/` + `versions/`
  wire `openssl`, `curl`, and `libwebsockets` for Linux, macOS, and Windows.

---

## Building, Testing & Quality Gates

[Build and test from source on Windows 11 or Ubuntu under WSL 2](CONTRIBUTING.md#windows-11-and-ubuntu-on-wsl).

Requires CMake 3.31+, a C++23 compiler (GCC 13+, Clang 18+ with libc++, Clang 19+ with libstdc++,
Apple Clang, or MSVC 19.44+), OpenSSL 3+, libcurl 7.85+ (thread-safe init), libwebsockets, and
pkg-config on Unix. CMake fetches pinned SHA-256 archives of `secp256k1 0.8.0`, private `Glaze 9.1.0`,
`Catch2 3.16.1`, and (opt-in) `Google Benchmark 1.10.0`.

```sh
# Ubuntu 24.04 includes CMake 3.28. Use pipx for CMake 3.31 or later.
sudo apt install build-essential git pipx pkg-config clang-format libssl-dev libcurl4-openssl-dev libwebsockets-dev
pipx install cmake
export PATH="$HOME/.local/bin:$PATH"
# macOS
brew install cmake pkg-config openssl curl libwebsockets

make build            # Release build (libraries, CLI, examples, tests)
make test             # Run Catch2, corpus replay, SplitMix64 PBT, WS loopback, parse benchmark
make lint             # Check clang-format compliance
make consumers        # Verify installed find_package + FetchContent + README examples
make docs             # Build Doxygen 1.18 API reference (zero warnings enforced)
make bench            # Build and dry-run Google Benchmark suite
```

Sanitizers, static analysis, and fuzzing:

```sh
# Debug ASan + UBSan (halt-on-error)
make debug CMAKE_ARGS="-DPOLYMARKET_ENABLE_SANITIZERS=ON"
ctest --test-dir build-debug --output-on-failure

# ThreadSanitizer
make debug BUILD_DIR=build-tsan CMAKE_ARGS="-DPOLYMARKET_ENABLE_THREAD_SANITIZER=ON"
ctest --test-dir build-tsan --output-on-failure

# Clang-Tidy static analysis on library targets
make tidy CMAKE_ARGS="-DCMAKE_CXX_COMPILER=clang++-18 -DCMAKE_CXX_FLAGS=-stdlib=libc++"

# LLVM Clang libFuzzer targets (keep seed corpus clean via build-fuzz/work)
make fuzz CMAKE_ARGS="-DCMAKE_CXX_COMPILER=clang++-19"
mkdir -p build-fuzz/work
./build-fuzz/tests/fuzz/polymarket_fuzz_clob_json build-fuzz/work tests/fuzz/corpus/clob_json -runs=3000
```

---

## Runtime & Safety Guarantees

- **HTTP transport:** Automatic thread-safe libcurl initialization, single-handle HTTP/2 TLS
  keep-alive connection reuse, bounded 64 MiB responses (`max_response_bytes = 0` disables), header
  injection validation, credential-safe redirect handling, and 30s default / 10s connect timeouts.
- **Numeric contracts:** `uint256_t` preserves all 256 bits in decimal and hex conversions. `Decimal`
  uses checked signed 64-bit arithmetic scaled by `10^6`, truncating extra fractional digits and
  throwing on malformed input or overflow; negative values clamp to zero on unsigned scaling.
- **WebSocket safety:** Bounded 1 MiB reassembled messages, service-thread callbacks safe against
  in-callback disconnect or destruction, exception containment, and separate `/ws/market` and
  `/ws/user` clients. Externally serialize operations on each client instance.

<details>
<summary><strong>Troubleshooting (macOS / Linux / Windows / Live Endpoints)</strong></summary>

- **macOS OpenSSL / libwebsockets not found:** Export
  `CMAKE_PREFIX_PATH="$(brew --prefix openssl);$(brew --prefix curl);$(brew --prefix libwebsockets)"`
  and `PKG_CONFIG_PATH="$(brew --prefix openssl)/lib/pkgconfig:$(brew --prefix libwebsockets)/lib/pkgconfig"`.
- **Apple Clang lacks libFuzzer:** Install Homebrew LLVM (`brew install llvm`) and pass
  `CMAKE_ARGS="-DCMAKE_CXX_COMPILER=$(brew --prefix llvm)/bin/clang++"` to `make fuzz`.
- **Data API v1 HTTP 410:** Upstream retired Data API v1; `polymarket::data::Client` routes
  automatically to `https://data-api.polymarket.com/v2/` and `clob::Client::price_history()` routes
  to `/v2/prices-history` on the default CLOB host.
- **CLOB geoblocking:** International trading endpoints are subject to geographic restrictions.
  Call `clob::Client::check_geoblock()` before authenticated trading, or use `polymarket::us::Client`
  for eligible US accounts.

</details>

---

See [ARCHITECTURE.md](ARCHITECTURE.md), [CONTRIBUTING.md](CONTRIBUTING.md),
[docs/authentication.md](docs/authentication.md), [docs/order-building.md](docs/order-building.md),
[CHANGELOG.md](CHANGELOG.md), [RELEASING.md](RELEASING.md), and [SECURITY.md](SECURITY.md).
