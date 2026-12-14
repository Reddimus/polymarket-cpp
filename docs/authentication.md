# Authentication

Polymarket US and Polymarket International CLOB use separate authentication schemes and hosts.

## Polymarket US (Ed25519)

Construct `polymarket::us::Client` and call `set_credentials({key_id, secret_key})`. The SDK
validates a 64-byte decoded base64 secret (`seed || pubkey`) and signs `timestamp + method + path`
(query string and body excluded) using the first 32 bytes as an Ed25519 seed. Requests send
`X-PM-Access-Key`, `X-PM-Timestamp` (Unix milliseconds), and `X-PM-Signature`.

Consult [docs.polymarket.us](https://docs.polymarket.us/) for key provisioning and eligibility.

### `polymarket-us-cli` Protocol

- **Public read-only exploration (no credentials):** `--public-health`, `--public-markets [N]`, and
  `--public-book <slug>` (add `--pretty` for formatted tables).
- **Authenticated JSON stdin/stdout runner:** Pass `--credentials <path>` pointing to a restricted
  JSON file (`{"key_id":"...","secret_key":"..."}`) or single-line `key_id:secret_key` file. Pipe
  one JSON command on stdin (`get_account`, `get_balance`, `get_order`, `get_orders`,
  `get_positions`, `place_order`, `cancel_order`) and read `{ok:true,result:...}` or
  `{ok:false,error:{code,message}}` on stdout.

Keep secrets outside source control and shell history.

## Polymarket International CLOB (L1 EIP-712, L2 HMAC, Builder)

- **L1 authentication:** `clob::Client::authenticate(private_key, funder, sig_type)` signs a
  `ClobAuth` EIP-712 message on `ClobAuthDomain` and derives L2 API credentials via
  `GET /auth/derive-api-key`.
- **L2 authentication:** Subsequent account, order, cancellation, heartbeat, and builder endpoints
  attach `POLY_ADDRESS` (signer checksum address), `POLY_API_KEY`, `POLY_SIGNATURE`
  (`base64url(hmac_sha256(secret, ts + method + path + body))` with any `?query` excluded from
  `path`), `POLY_TIMESTAMP`, and `POLY_PASSPHRASE`.
- **Builder attribution:** Calling `set_builder_credentials(...)` attaches `POLY_BUILDER_*` headers
  on order submissions.
- **Deposit wallet (`SignatureType::Poly1271`):** Requires a non-zero deposit-wallet `funder`
  address; V2/V3 orders are wrapped using Solady's `TypedDataSign` EIP-1271 format.

See [docs.polymarket.com](https://docs.polymarket.com/) for international wallet setup.
