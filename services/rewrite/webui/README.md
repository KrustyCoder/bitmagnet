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
- File details: click a title to inspect size, hash, and 50 files at a time; original path components reconstructed from the tokenized directory tree. Legacy v1 rows display an explicit unavailable state. This is a paginated path listing, not a fully interactive expandable tree. The complete bounded layout is read on demand; exceptionally large layouts may exceed the current response/display cap.
- Filters: title, minimum/maximum exact MiB size bounds, single/multiple files (v2), ascending/descending hash order. All filters are applied by parameterized ClickHouse queries before LIMIT; cursor preserves filters. No exact count, full-text index, availability, genre/year/codec facets or arbitrary sort yet.
- Separate optional administrator dashboard: process counters, ClickHouse/S3 health, physical row estimates and on-disk bytes from system.parts. No destructive operation. Optional manual TMDB association and details/poster display described below.
- Remaining legacy parity: automatic classifier/TMDB discovery and rematch queue, tags, deletion/blocking, reprocessing, advanced media facets, Torznab, GraphQL compatibility, localization, admin mutations and dashboards beyond this overview. Legacy Angular stays available for rollback.

## Verification and performance measurement

Backend CTest includes webui-renderer (escaping, malformed hashes, cursor, error states, size formatting and synthetic render size/timing). The HTTP adapter suite checks real HTTP route behavior against simulated storage: Basic auth separation, CSP, no credentials in HTML, query escaping, invalid limits and API rejection. Build with docker compose build backend.

For end-to-end comparison on the same host, index data, query and network settings: measure first load transferred bytes, script bytes, request count, LCP, INP and browser CPU, plus backend query p50/p95/p99 and RSS. Use browser devtools or scripted real browser runs (cold and warm caches, at least 3 repetitions). Collect VictoriaMetrics webui route duration histogram. The native page requests zero JavaScript, CSS is inline, and initial load is one HTML response excluding browser-generated favicon probing, optional authentication round trip and infrastructure. This is a design property, not proof of total latency reduction. Compare same search result count and equivalent functionality; Angular's full feature set is larger. Server rendering shifts work to backend; do not claim throughput gains without benchmark. Renderer test prints representative HTML bytes and local CPU time only, excluding DB/network/browser work.

Status: initial native read-only frontend and test code added; full stack Docker and real browser/ClickHouse tests still required. No legacy Angular source removed.

## Administration and TMDB

Set ADMIN_PASSWORD to a distinct random 32–128-character ASCII URL-safe password; visit /admin and authenticate as admin. The read-only UI credential cannot access the admin route or mutate data; admin credentials do not authorize ingestion/metrics/search API. The only new write is a CSRF-token-protected POST to link a confirmed movie/TV ID. No user-provided external URLs or raw torrent titles are sent to TMDB. Browser Basic auth and internal HTTP are development-only; use HTTPS for remote access. The admin token is generated per process, not stored or logged.

Set TMDB_READ_TOKEN to your TMDB API read access token (optional). The backend fetches details from the fixed TMDB v3 movie or TV endpoint only after an administrator supplies a verified ID. Title, date, overview and poster path are persisted in the separate media_links table; re-linking replaces the association. No automatic guesses, background classification, external request on every page, or bulk import. TMDB errors are logged generically. Configure TMDB_POSTERS=true to render validated poster paths using the TMDB HTTPS CDN with no referrer; the browser connects to the CDN and can reveal its IP. Default false. No local image caching is implemented; review TMDB terms and approved branding assets before public deployment. The attribution notice is included in detail and About sections.

Fresh database volumes initialize 003-media-links.sql. On an existing volume, apply only that additive SQL script with an authorized ClickHouse client before enabling TMDB. This does not rewrite, migrate or drop existing data. The dashboard and file view remain available if the media table is absent, but linking is disabled. Media rows are keyed per infohash; no classifier-equivalence dedup yet. Validate the existing single-writer deployment and ClickHouse version before use.

Verification: updated renderer tests and mocked HTTP cases cover escaped paths, filter cursor, file listing, invalid offset, auth separation and invalid admin POST. Live TMDB requests, real ClickHouse query/schema checks, C++ build and Alpine Docker integration remain outstanding. No claim of full legacy parity.

TMDB references: https://developer.themoviedb.org/docs/authentication-application ; https://developer.themoviedb.org/docs/image-basics ; https://developer.themoviedb.org/docs/faq
