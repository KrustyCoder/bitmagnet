# Native C++ WebUI

The original root webui uses Angular 18, Apollo GraphQL, RxJS, Angular Material and TypeScript. The new rewrite does not build or serve that bundle. It renders a lightweight responsive, accessible search page directly in the existing C++ backend; no separate server, runtime, NPM dependency or client JavaScript. No changes to the legacy production WebUI or database. New route /ui (also /) is read-only and optional.

## Enable

Set UI_PASSWORD to a distinct random password using 32–128 ASCII letters/digits/hyphen/underscore/dot. Generate e.g. openssl rand -hex 32. Do not commit credentials. Rebuild the backend and start the isolated stack:

    docker compose build backend
    docker compose up -d

Visit http://127.0.0.1:38080/ui; HTTP Basic username bitmagnet, password UI_PASSWORD. The API ingestion and metrics tokens are separate and Basic credentials do not authorize any API request. No password is embedded in HTML, JavaScript, links, query strings or logs. Basic authentication is suitable only on loopback or behind an authenticated HTTPS deployment; do not expose plaintext HTTP publicly. The existing Compose port is loopback-only. Browser basic auth caches credentials; use a private browser session or clear saved credentials to log out. Unset UI_PASSWORD to disable the interface.

## What is implemented

- Title substring search using the same Index interface and parameterized ClickHouse query as the current REST API.
- 25/50/100 page sizes, keyset/cursor pagination; fetch one additional result to determine next-page availability. No exact count, facets or OFFSET queries. Browser Back and First page navigation.
- Name, binary-hash-to-hex infohash and exact unsigned size formatted for display. Responsive layout, system fonts, light/dark mode, accessible forms, keyboard focus and clear empty/error states. No remote assets.
- Strict output escaping for titles and query strings, known hash validation, bounded result counts, CSP preventing script and external resources, no-store, no-referrer. UI authentication distinct from other endpoints. Separate VictoriaMetrics webui route counter/latency histogram and structured generic failure logs (no names or queries).
- Still uses the current single backend worker pool and title decoding/substring search; query latency may dominate. No new DB table, search index or mutation.
- NOT implemented: full Angular feature parity (file browser, filters/facets/sorting, classification/TMDB details, posters, tags, deletion, admin dashboard/reprocess, Torznab, localization). Requires corresponding API and data support. Legacy WebUI is preserved as rollback; this replacement covers the currently available rewrite search functionality.

## Verification and performance measurement

Backend CTest includes webui-renderer (escaping, malformed hashes, cursor, error states, size formatting and synthetic render size/timing). The HTTP adapter suite checks real HTTP route behavior against simulated storage: Basic auth separation, CSP, no credentials in HTML, query escaping, invalid limits and API rejection. Build with docker compose build backend.

For end-to-end comparison on the same host, index data, query and network settings: measure first load transferred bytes, script bytes, request count, LCP, INP and browser CPU, plus backend query p50/p95/p99 and RSS. Use browser devtools or scripted real browser runs (cold and warm caches, at least 3 repetitions). Collect VictoriaMetrics webui route duration histogram. The native page requests zero JavaScript, CSS is inline, and initial load is one HTML response excluding browser-generated favicon probing, optional authentication round trip and infrastructure. This is a design property, not proof of total latency reduction. Compare same search result count and equivalent functionality; Angular's full feature set is larger. Server rendering shifts work to backend; do not claim throughput gains without benchmark. Renderer test prints representative HTML bytes and local CPU time only, excluding DB/network/browser work.

Status: initial native read-only frontend and test code added; full stack Docker and real browser/ClickHouse tests still required. No legacy Angular source removed.
