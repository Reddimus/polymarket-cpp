# Releasing

Pushing a signed `vX.Y.Z` tag triggers `.github/workflows/release.yml`,
which verifies that the tag matches `CMakeLists.txt` `PROJECT_VERSION`,
extracts release notes from the matching `## [X.Y.Z]` section of
`CHANGELOG.md`, and publishes the GitHub Release.

## Pre-release competitive quality bar

Right before cutting a new release, benchmark the release candidate against the
strongest real-world C++ exchange, signing, and prediction-market SDKs. The
release target is **top 2 in every applicable category**, backed by
reproducible evidence:

- **Features:** accurate US and legacy CLOB surface, typed Gamma and Data API v2
  models, signing correctness, decimal/full-width ID safety, and WebSocket
  lifecycle reliability.
- **Testing:** deterministic offline unit, decimal-overflow, HTTP-bounds,
  signing, WebSocket-lifetime, and consumer (`make consumers`) tests with zero
  live orders and no redundant bloat.
- **Documentation:** accurate, concise `README.md`, `CONTRIBUTING.md`,
  `docs/authentication.md`, `docs/order-building.md`, and `CHANGELOG.md`.
- **Visual aids:** use images, videos, GIFs, SVGs, and Mermaid diagrams
  wherever they clarify architecture, signing/order flows, or workflows as much
  as reasonably possible.
- **Time/space complexity and performance:** measured signing, JSON parsing,
  allocation, and request/WebSocket latency under realistic workloads.
- **UI/UX, animations, and visual fidelity** *(where applicable to documentation
  assets or CLI/example output)*: clear hierarchy, scannable layout, and readable
  presentation.
- **User and contributor friendliness:** clear onboarding for both
  non-technical evaluators (supported scope, setup, limitations) and
  developers/contributors (`make build test lint consumers`, clear static-module
  boundaries).
- **System design and architecture:** acyclic static module layering (core,
  hash, HTTP, crypto, US, CLOB), private Glaze boundaries, and explicit typed
  errors.
- **Repository leanness and density:** high delivered value per line relative to
  total standing across the other categories—keep documentation, comments, and
  tests as short as reasonably possible without dropping real clarity or
  coverage.

Before every release, actively look for **new categories** relevant to the
library and refresh the list of **competitors and reference examples** so blind
spots do not accumulate across releases.

## Release checklist

1. Run local gates on the release candidate:

   ```sh
   make build test lint consumers
   npx --yes markdownlint-cli2 "**/*.md"
   ```

2. Confirm `CMakeLists.txt` `PROJECT_VERSION` matches `X.Y.Z` and
   `CHANGELOG.md` contains a populated `## [X.Y.Z]` section.
3. Merge the release preparation pull request to the default branch and confirm
   CI is green across Linux, macOS, and Windows.
4. Create and push an SSH-signed `vX.Y.Z` tag and publish the GitHub Release:

   ```sh
   git tag -s vX.Y.Z -m "vX.Y.Z"
   git push origin vX.Y.Z
   ```

5. Verify `.github/workflows/release.yml` publishes the GitHub Release and
   documentation site, then open a follow-up pull request updating the `vX.Y.Z`
   release archives and SHA-256 / SHA-512 / git-tree hashes in
   `Formula/polymarket-cpp.rb`, `ports/polymarket-cpp/portfile.cmake`, and
   `versions/p-/polymarket-cpp.json` (plus `versions/baseline.json`).
