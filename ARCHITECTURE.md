# Architecture

`polymarket-cpp` is organized as an acyclic stack of C++23 static libraries with strict separation
between public API headers (`include/polymarket/**`) and private implementation utilities
(`src/detail/**`).

![SDK Architecture](docs/assets/architecture.svg)

## Module Graph

```mermaid
flowchart TD
    SDK["polymarket (INTERFACE)"] --> CLOB["polymarket_clob"]
    SDK --> Gamma["polymarket_gamma"]
    SDK --> Data["polymarket_data"]
    SDK --> US["polymarket_us"]
    CLOB --> Crypto["polymarket_crypto"]
    CLOB --> HTTP["polymarket_http"]
    Gamma --> HTTP
    Data --> HTTP
    US --> Crypto
    US --> HTTP
    Crypto --> Secp["secp256k1 0.8.0 (private)"]
    Crypto --> Core["polymarket_core"]
    HTTP --> Core
    Core --> Hash["polymarket_hash (Keccak-256)"]
```

- **`polymarket_hash`:** Standalone Ethereum Keccak-256 (`0x01` domain separator) placed beneath
  `polymarket_core` so `Address::to_checksum()` avoids any static-archive link cycle with
  `polymarket_crypto`.
- **`polymarket_core`:** `Result<T>` (`std::expected`), `Error`, `Decimal`, `uint256_t`, `Address`,
  `Bytes32`, `PaginatedResponse<T>`, `RetryPolicy`, and `RateLimiter`.
- **`polymarket_http`:** RAII libcurl wrapper maintaining a persistent `CURL*` handle for HTTP/2
  ALPN (`CURL_HTTP_VERSION_2TLS`) and TCP keep-alive reuse, with bounded response buffers (64 MiB
  default), header validation, and credential-safe redirect suppression.
- **`polymarket_crypto`:**
  - `secp256k1.cpp`: Key verification, public-key derivation, RFC 6979 recoverable signing, and
    `ecrecover` backed directly by `bitcoin-core/secp256k1 0.8.0`.
  - `eip712.cpp`: Domain separators and typed-data hashing for `ClobAuth`, legacy V1 `Order`,
    CLOB V2 / Exchange V3 `OrderV2` (11 signed fields; `expiration` carried out-of-struct on the
    wire), and Solady `TypedDataSign` wrapped `Poly1271` deposit-wallet signatures.
  - `ed25519.cpp` & `hmac.cpp`: OpenSSL 3+ Ed25519 (Polymarket US) and HMAC-SHA256 / Base64URL
    (CLOB L2 & Builder headers).
- **`src/detail/` (private):**
  - `json.hpp`: Shared Glaze 9.1.0 read/write options (`validate_trailing_whitespace`,
    `skip_null_members`), exact integer conversion, and scalar parsers. Glaze stays strictly private
    to compiled `.cpp` units and is never installed.
  - `clob_parsers.hpp` & `clob_ws_parser.hpp`: Single-source decoders shared by REST clients,
    WebSocket dispatch, benchmarks, and `libFuzzer` targets.
  - `wide.hpp`: Exact 128-bit multiply-divide (`mul_div`) with portable fallback when `__uint128_t`
    is unavailable.
  - `ws_runtime.hpp` & `callback_slot.hpp`: Lock-safe libwebsockets service-thread lifecycle that
    permits callbacks to disconnect or destroy their owning client safely.

## Platform Clients

| Module | Transport | Auth Scheme | Wire Format |
| --- | --- | --- | --- |
| `polymarket_clob` | HTTP/2 + Retry + RateLimiter + `libwebsockets` | L1 EIP-712, L2 HMAC-SHA256, optional Builder headers | Glaze reflection structs (`OrderV1Wire`, `OrderV2Wire`) + typed parsers |
| `polymarket_gamma` | HTTP/2 keep-alive | Public read-only | Typed Glaze models (`Event`, `Market`, `Series`, `Tag`, `Sport`, `SearchResults`) + raw overloads |
| `polymarket_data` | HTTP/2 keep-alive (`/v2/*` prefix normalization) | Public read-only | Typed Data API v2 models (`HealthStatus`, `Position`, `Activity`, `Trade`, `TokenHolders`, `UserValue`, `OpenInterest`, `LiveVolume`, `LeaderboardEntry`) |
| `polymarket_us` | Dual-host HTTP/2 (`gateway` + `api`) + `libwebsockets` | Ed25519 (`X-PM-*` headers over `timestamp+method+path`) | Both raw JSON strings (CLI compatibility) and typed Glaze models |

## Concurrency & Error Contracts

- Clients are **move-only** and require **external synchronization** for concurrent calls on the
  same instance. Moved-from clients return explicit `ErrorCode::ValidationError`.
- WebSocket callbacks execute on a dedicated service thread, catch exceptions at the boundary, and
  reassemble fragmented payloads up to 1 MiB.
- Write operations (`POST /order`, `DELETE /order`, `POST /v1/orders`) start on a fresh
  connection to prevent libcurl from replaying a write after a stale connection closes.
  If the response is lost, check the order status before resubmitting. GET requests
  reuse connections and honor configured retries.
