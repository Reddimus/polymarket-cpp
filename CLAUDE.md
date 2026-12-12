# Development guide

Read README.md for supported scope, dependencies, and runtime policies.
Run make build test lint consumers before submitting. CI tests Linux,
macOS, and Windows. Use C++23, tabs, 100 columns, and explicit local types
except iterators, structured bindings, and lambdas.

Static modules separate core types/errors, HTTP, crypto, US, and legacy
CLOB. The hash primitive sits below core/crypto to avoid static archive
cycles. Glaze is private; common checked numeric/JSON helpers are in
src/detail. Every public Gamma/Data method must link and fail explicitly
until implemented. Do not claim complete platform or CLOB V2 coverage.
Keep deterministic full-width ID, decimal overflow, HTTP bounds, signing,
WebSocket lifetime, and consumer integration regressions. No live orders
belong in default tests. Keep comments and documentation concise.

## Pre-release council

Right before creating a new release (or when running the `council` skill),
evaluate the frozen candidate against every applicable category in
[RELEASING.md](RELEASING.md) (plus newly identified categories) and benchmark it
against real-world peer SDKs using frozen, reproducible evidence.

- **Panel and effort:** Use two independent read-only judges—the current model
  and a model from another family (falling back to the same family one tier down
  if unavailable). Run at `medium` effort until top 2 in every applicable
  category is reached, then re-verify with both judges at `xhigh`.
- **Attribution and privacy:** Keep council briefs, evidence bundles, and
  verdicts private (outside Git). Do not add council score tables, model names,
  or tool attribution to commit messages, pull requests, or repository files
  (this overrides the `council` skill's default PR score table).
