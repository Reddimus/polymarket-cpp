# Order Building

## Polymarket US Orders

Use `polymarket::us::OrderRequest` with `us::Client::place_order()` or `place_order_typed()`.
Supported sides (`buy`/`buy_long`, `sell`/`sell_long`, `buy_short`, `sell_short`), order types
(`limit`, `market`), time-in-force values (`gtc`, `ioc`, `day`, `gtd`, `fok`), and `goodTillTime`
expirations are validated before transmission. See [client.hpp](../include/polymarket/us/client.hpp).

## Polymarket International CLOB V2 & Exchange V3 Orders

`LimitOrderBuilder` and `MarketOrderBuilder` support both **CLOB V2 / Exchange V3** (`build_v2()`)
and legacy V1 (`build()`):

- **V2 token orders:** Set `.token_id(id)` to target `EXCHANGE_V2` (or `NEG_RISK_EXCHANGE_V2` for
  neg-risk markets) with EIP-712 domain version `"2"`.
- **Exchange V3 position orders:** Set `.position_id(id)` (mutually exclusive with `token_id`) to
  target `EXCHANGE_V3` with EIP-712 domain version `"3"`.
- **V2/V3 fields:** Optional `.metadata(Bytes32)`, `.builder_code(Bytes32)`, `.defer_exec(bool)`,
  `.post_only(bool)`, and out-of-struct `.expiration(unix_seconds)` (carried in JSON, excluded from
  the EIP-712 `OrderV2::struct_hash()`).
- **Signing:** Call `clob::Client::sign_order_v2(private_key, signable)` (automatically handles
  standard ECDSA and Solady `Poly1271` wrapped signatures) followed by `post_order()` or
  `post_orders()`.

## Numeric Precision Rules

- Always construct prices and sizes from decimal strings (`Decimal("0.55")`).
- `Decimal` stores signed 64-bit values scaled by `10^6`, truncating extra fractional digits and
  throwing on malformed text or arithmetic overflow.
- Order amounts compute `floor(shares * price / 10^6)` through checked 128-bit `mul_div`.
- `uint256_t` preserves full 256-bit token and position IDs; never convert IDs through `double`.
