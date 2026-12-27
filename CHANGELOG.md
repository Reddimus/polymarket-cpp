# Changelog

All notable changes to **polymarket-cpp** are recorded here. The format
follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and
the project uses [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.6.1] - 2026-12-26

### Performance

- Format fixed-point prices and sizes with integer conversion, avoiding a
  locale-aware stream for every decimal in an order book.

### Fixed

- **WebSocket shutdown:** Stop delivering queued messages after disconnect
  and cancel pending callbacks on destruction. CLOB and US callbacks can
  shut down each other's streams without waiting on each other's threads.
  Defer joining workers retired from callbacks and reap exited workers
  non-blockingly using OS-level exit checks without a background thread,
  keeping each pool alive across teardown so callbacks and `connect()`
  never block joining another worker.
- **Transport and secret hygiene:** Prevent HTTPS requests from redirecting
  to plaintext HTTP, enforce TLS peer and host verification explicitly,
  cleanse HTTP header maps, default headers, `curl_slist` nodes, proxy
  password storage, CLOB auth request headers, and outbound WebSocket
  frame/auth buffers (without intermediate `std::ostringstream` copies)
  with `OPENSSL_cleanse`, and JSON-escape all fields in US WebSocket
  subscribe frames.
- **CLI warnings:** Remove an unused helper in `polymarket-us-cli` so strict
  `-Wall -Wextra -Wpedantic -Werror` builds succeed cleanly.
- Keep HTTP status lines out of response headers when a reason phrase contains a colon.
- **HTTP writes:** Start writes on a fresh connection so libcurl cannot
  repeat them when a reused connection closes without a response. GET
  requests continue to reuse connections.
- **US account reads:** Keep `get_account` as an alias for `get_balance` in the SDK
  and CLI. Both use the documented `GET /v1/account/balances` endpoint. The previous
  `/v1/account` request returned HTTP 404.
- **CLOB L2 HMAC authentication:** Decode both URL-safe (`-_`) and standard
  (`+/`) base64 API secrets in `crypto::generate_l2_signature()`,
  `clob::Client::authenticate()`, and `clob::Client::set_builder_credentials()`,
  and emit padded URL-safe base64 (`=`) signatures matching Polymarket's CLOB
  L2 contract. Tighten base64 length/padding validation and guard `hmac_sha256`
  against oversized keys.
- **Ed25519 safety & US auth helper:** Guard moved-from `Ed25519PrivateKey`
  instances against null dereference in `public_key()` and `sign()`, switch
  `crypto::generate_us_auth_headers()` from Unix seconds to Unix milliseconds
  (excluding query strings from the signed path), and zeroize temporary seed,
  decoded secret, and stored credential buffers with `OPENSSL_cleanse` across
  crypto, CLOB, US, WebSocket, and CLI modules.
- **US HTTP error classification & CLI safety:** Map non-2xx Polymarket US
  HTTP responses via `Error::from_http_status()` so status codes and
  `ErrorCode` categories (including `AuthError`, `NotFoundError`,
  `RateLimitError`, and `ServerError`) are preserved, prioritize typed
  `ErrorCode` over textual matching in `polymarket-us-cli` so HTTP 429 rate
  limits classify as retryable `"transport"` errors (exit 4), and avoid echoing
  credential file contents on JSON parse failures.
- **OrderBuilder & CLOB builder contracts:** Enforce tick-size alignment on
  limit and market prices, honor `post_only(true)` rejection on market orders,
  preserve explicit positive expirations on V1 market orders, require positive
  expirations for V2/V3 `GTD` orders, and pre-populate
  `token_id` in `clob::Client::limit_order()` and `market_order()`.
- **HTTP, pagination, and WebSocket hygiene:** Percent-encode cursors in
  `build_paginated_query()`, deduplicate `http::Client::set_default_header()`
  case-insensitively, validate proxy username/password strings, avoid sending
  form-encoded body headers on bodyless `DELETE` requests, bind local
  libwebsockets protocol handlers via `local_protocol_name` without advertising
  spurious `Sec-WebSocket-Protocol` headers, and join WebSocket workers when
  handshakes close early.

### Documentation

- Add separate build and test instructions for native Windows 11 x64 and
  Ubuntu 24.04 or 26.04 on WSL 2 in `CONTRIBUTING.md`.

## [0.6.0] - 2026-12-14

### Added

- **CLOB V2 & Exchange V3 EIP-712 support:** Polygon (`137`) and Amoy (`80002`)
  contract configs (`EXCHANGE_V2`, `NEG_RISK_EXCHANGE_V2`, `EXCHANGE_V3`,
  `COLLATERAL_USDC_V2`), `SignatureType::Poly1271`, `OrderV2` struct/typeHash
  hashing (with out-of-struct `expiration`), Solady EIP-1271 deposit-wallet
  signing, and V2/V3 `OrderBuilder` options (`position_id`, `metadata`,
  `builder_code`, `defer_exec`, `build_v2()`).
- **Complete CLOB REST coverage:** Real HTTP + Glaze implementations for
  `server_version`, `book`/`order_book`, `books`, batch `prices`/`midpoints`/`spreads`,
  `price_history` (routed to Data API v2 on default host), `markets`,
  `api_keys`, `delete_api_key`, V2/V3 `sign_order_v2`/`post_order`/`post_orders`
  (with optional builder headers), `order`, `orders`, `cancel_order`,
  `cancel_orders`, `cancel_all`/`cancel_all_orders`, `cancel_market_orders`,
  `trades`, `balance_allowance`, `update_balance_allowance`, `notifications`,
  `delete_notifications`, `is_order_scoring`, `are_orders_scoring`,
  `closed_only_mode`, `post_heartbeat`, `builder_api_keys`, and
  `revoke_builder_api_key`.
- **Real Gamma API client:** Typed Glaze models (`Event`, `Market`, `Series`,
  `Tag`, `Sport`, `SearchResults`) and full HTTP implementations for `events`,
  `event_by_id`, `event_by_slug`, `markets`, `market_by_id`, `market_by_slug`,
  `series`, `series_by_ticker`, `tags`, `sports`, and `search_typed`, while
  retaining raw JSON string overloads.
- **Real Data API v2 client:** Typed Glaze models and HTTP implementations for
  `/v2/status` (`health`), `positions`, `closed_positions`, `activity`,
  `trades`, `holders`, `value`, `open_interest`, `live_volume`, and
  `leaderboard`, while retaining raw JSON compatibility overloads.
- **Polymarket US typed models & CLI explorer:** Typed Glaze-decoded methods
  (`get_health_typed`, `get_markets_typed`, `get_events_typed`,
  `get_orderbook_typed`, `get_balance_typed`, `get_positions_typed`,
  `get_orders_typed`, `get_order_by_id_typed`, `place_order_typed`) and
  read-only public terminal flags (`--help`, `--public-health`,
  `--public-markets`, `--public-book`, `--pretty`) on `polymarket-us-cli`.
- **Fuzzing, PBT, and benchmarks (Closes `#30`):** Opt-in Clang `libFuzzer`
  targets (`POLYMARKET_BUILD_FUZZERS=ON`), compact seed/malformed corpus under
  `tests/fuzz/corpus/` replayed deterministically in CTest under ASan+UBSan,
  deterministic SplitMix64 property-based tests for wide math and EIP-712
  hashing, and an opt-in Google Benchmark v1.10.0 suite (`POLYMARKET_BUILD_BENCHMARKS=ON`).
- **Documentation, visuals, CI & packaging:** Doxygen 1.18 configuration
  (`docs/Doxyfile`) and GitHub Pages workflow, `ARCHITECTURE.md`, SVG
  architecture and order-flow diagrams, VHS terminal demo GIF, `.clang-tidy`,
  `.gitattributes`, `clang-tidy-18` / `TSan` / `clang++-19` fuzzer CI jobs,
  vcpkg port/registry overlay (`vcpkg.json`, `ports/`, `versions/`), and
  Homebrew formula (`Formula/polymarket-cpp.rb`).

### Changed

- Pinned FetchContent archives by URL and SHA-256: `glaze v9.1.0`,
  `bitcoin-core/secp256k1 v0.8.0`, `Catch2 v3.16.1`, and `google/benchmark v1.10.0`.
- Replaced manual CLOB JSON string concatenation (`ObjectBuilder`) with typed
  Glaze reflection and shared parsers (`src/detail/clob_parsers.hpp`).
- Enabled `-fno-sanitize-recover=all` under `POLYMARKET_ENABLE_SANITIZERS=ON`,
  migrated `secp256k1.cpp` key derivation off deprecated OpenSSL `EC_KEY` APIs,
  and enabled HTTP/2 TLS keep-alive reuse tracking in `polymarket::http::Client`.

## [0.5.0] - 2026-10-25

### Fixed

- Preserve full-width uint256 decimal values; reject oversized/invalid hex.
- Check decimal parsing, arithmetic, scaling, and floating conversions;
  preserve negative fractional signs. Invalid values and overflow now throw.
- Join/retire WebSocket workers safely across moves, callback destruction,
  and reconnects; assemble bounded messages and preserve TLS runtime state.
- Release replaced callbacks outside their mutex and preserve native POST
  redirect behavior.
- Bound HTTP responses and callbacks, validate headers, restrict protocols,
  inherit configured timeouts, and protect credentials across redirects.
- Encode US query values, validate complete JSON and integer conversions,
  and contain exceptions at the CLOB WebSocket callback boundary.
- Define all declared Gamma methods and replace fabricated CLOB results
  with explicit unsupported errors. Validate metadata and order acceptance.
- Match current US order fields (amount price, numeric quantity, tif, manual
  indicator, and GTD expiration); escape bodies and reject unsupported IDs.
- Separate CLOB market/user sockets, match authenticated subscription JSON,
  retain raw user events/trade sides, and reject unknown WebSocket tick sizes.
- Remove the core/crypto static-link cycle through a shared hash module.
- Correct installed dependencies, private include paths, version reporting,
  incremental/Debug builds, strict lint, hooks, and concise documentation.

### Changed

- Require CMake 3.31, OpenSSL 3, libcurl 7.85, and private Glaze 9.
- Disable tests/examples/apps/LTO by default in embedded builds and retain
  parent compiler flags. Add sanitizer and consumer integration checks.

## [0.4.3] - 2026-05-19

- Add shared C++ formatting/editor settings and clarify SDK coverage.
- Complete the license holder name.

## [0.4.2] - 2026-05-14

- Deprecate legacy CLOB V1 trading after the upstream V2 cutover.

## [0.4.1] - 2026-05-12

- Remove unsupported US WebSocket application heartbeat frames.

## [0.4.0] - 2026-05-12

- Replace nlohmann/json with private Glaze parsing in the CLI and CLOB WebSocket.
- Add JSON shape regressions and a parse benchmark.

## [0.3.1] - 2026-05-10

- Align the JSON FetchContent name with downstream consumers.

## [0.3.0] - 2026-05-10

- Implement CLOB WebSocket channels and secp256k1 public-key recovery.
- Fix undefined rotation in Keccak and Windows portability issues.
- Enable macOS tests and add Windows CI. Automatic CLOB reconnect remained
  incomplete; 0.5.0 documents explicit reconnects.

## [0.2.0] - 2026-05-04

- Add single-order lookup and the stdin/stdout JSON CLI protocol.

## [0.1.5] - 2026-05-03

- Add US trade subscriptions with shared slug validation.

## [0.1.4] - 2026-05-02

- Honor US order side/type instead of silently substituting buy/limit.

## [0.1.3] - 2026-05-02

- Clean up the previous US WebSocket worker before reconnecting.

## [0.1.2] - 2026-05-02

- Add the US market WebSocket subscriber and Ed25519 handshake.

## [0.1.1] - 2026-05-02

- Add a manual US account smoke test and preserve release-note literals.

## [0.1.0] - 2026-05-02

- Add selected US REST methods and Ed25519 authentication.
- Fix query overload recursion and transitive HTTP linking.
- Include legacy CLOB builders, crypto, and HTTP modules; Gamma/Data remained stubs.

[Unreleased]: https://github.com/Reddimus/polymarket-cpp/compare/v0.6.1...HEAD
[0.6.1]: https://github.com/Reddimus/polymarket-cpp/compare/v0.6.0...v0.6.1
[0.6.0]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.6.0
[0.5.0]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.5.0
[0.4.3]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.4.3
[0.4.2]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.4.2
[0.4.1]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.4.1
[0.4.0]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.4.0
[0.3.1]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.3.1
[0.3.0]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.3.0
[0.2.0]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.2.0
[0.1.5]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.1.5
[0.1.4]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.1.4
[0.1.3]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.1.3
[0.1.2]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.1.2
[0.1.1]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.1.1
[0.1.0]: https://github.com/Reddimus/polymarket-cpp/releases/tag/v0.1.0
