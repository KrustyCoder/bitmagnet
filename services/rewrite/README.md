# Experimental C++ crawler and replacement backend

This is a new, independently deployable vertical slice on the user-owned fork. It implements BEP51 discovery, v1 metadata-only retrieval through libtorrent 2.x, batched ingestion, exact SHA-1 infohash verification, SHA-256 content addressing, Zstandard-compressed S3 objects, ClickHouse indexing, and a small read API. It does NOT yet replace the production application, GraphQL schema, WebUI, classifier or PostgreSQL migration path. No production service or schema was edited.

## Build and smoke test

Docker and a network-enabled build host are required. Select a reviewed MinIO-compatible image by immutable digest and review ClickHouse and base-image versions before any production use. The rewrite crawler and ingestion/search backend are now C++17. The backend builds with Boost.Beast/Asio, Boost.JSON, libcurl, OpenSSL and Zstandard. Both C++ services use native musl builds and minimal multi-stage Alpine 3.24 runtime images. Runtime images omit development packages, compilers and Python; release binaries are stripped after tests. No Go build or runtime is needed by these services. The crawler uses Alpine's libtorrent-rasterbar 2.x and libcurl. ClickHouse and Vector also default to vendor Alpine variants. See [container image review and size audit](containers/README.md) for all seven services, overrides, validation and size measurement. Images and package versions still require immutable pinning before production.

From this directory, in a disposable environment, set CLICKHOUSE_PASSWORD, S3_ACCESS_KEY, S3_SECRET_KEY, INGEST_TOKEN (32+ characters), MINIO_IMAGE (reviewed image) using local secret management. Do not commit credentials. Optional CLICKHOUSE_IMAGE overrides the default 25.8-alpine tag.

    docker compose -f compose.yml up --build -d
    python3 smoke.py

The smoke test creates a tiny synthetic v1 info dictionary, verifies repeated submissions produce a single logical search result and check that replay does not perform an insert. Backend CTest self-test and local HTTP adapter test run during the Docker build. The HTTP test uses fake S3/ClickHouse servers with an independent AWS Signature V4 verifier; it verifies the Zstd frame signature, insert/replay, query cursor, health and metrics. It is not a real storage integration test. The crawler is disabled by default; no live DHT activity is necessary for the smoke test.

For a separate explicitly authorized network test, set DHT_SEEDS to comma-separated public IPv4:port addresses of reachable BEP51-capable nodes in a permitted network, then:

    docker compose -f compose.yml --profile crawler up --build crawler

No torrent payload downloads are requested; libtorrent upload_mode prevents piece requests, and stop_when_ready stops the transfer at the metadata boundary. Discovery samples are obtained by BEP51; one request per second and at most one per endpoint per process; discovered compact nodes expand a bounded frontier. A 32-torrent active limit, 1024 candidate queue, capped seen set, 2 MiB raw metadata limit and 8 MiB target batch bound memory. Frontier exhaustion requires restart or further scheduler work; this is not yet a full long-running DHT routing implementation. IPv6, rescrape, existing blocking policy and data parity are not implemented. The crawler retries a batch in memory on dependency outages, and halts visibly on permanent rejection. It does not yet have a crash-durable spool, graceful drain of all candidates, or a full metrics endpoint. Unacknowledged samples can be lost; do not treat it as a production crawler.

## Native WebUI

The new rewrite serves its search interface as C++-rendered HTML and CSS, without Angular, TypeScript, JavaScript, Node.js or an additional frontend container. Set UI_PASSWORD to an independent random URL-safe password (32–128 characters, e.g. openssl rand -hex 32); open http://127.0.0.1:38080/ui and log in as bitmagnet. Without the password, the interface is disabled. Search, size/file-count filters, hash order, cursor pagination, file details, optional TMDB media details/posters and a separately authenticated administration dashboard are supported. Set ADMIN_PASSWORD for admin access; TMDB_READ_TOKEN and TMDB_POSTERS are optional. Manual TMDB linking is the only new admin write. See [native UI scope and benchmark protocol](webui/README.md). Legacy Angular files remain for rollback; this is not full feature parity.

## Observability

VictoriaMetrics stores time-series data and VictoriaLogs stores application events. See [observability/README.md](observability/README.md). Set a separate random alphanumeric METRICS_TOKEN of at least 32 characters before starting Compose. The backend's metrics endpoint accepts this token instead of the ingestion token when configured. The crawler exposes its own metrics on port 9101 without publishing that port to the host. A Vector log shipper uses Docker's Fluentd forward driver, disk buffering and VictoriaLogs JSON lines ingestion; no Docker socket mount is needed.

## Tokenized metadata index

Fresh deployments default to INDEX_SCHEMA=v2: lossless versioned word IDs and literal fallback for titles and file paths, shared directory prefixes per torrent, binary hashes and column Zstd. The original info bytes remain unmodified in S3. See [metadata encoding and migration](metadata/README.md). Existing nonempty v1 indexes refuse v2 startup rather than silently hide their records; retain INDEX_SCHEMA=v1 until an explicit, verified migration. No automatic migration or deletion is performed.

## Adaptive dictionary and cross-torrent files

INDEX_SCHEMA=v3 enables automatically learned, versioned title and folder tokens on a fresh index. Existing v2 stays the default; nonempty schemas are protected from accidental switches. FILE_MATCH_INDEX=true enables per-file cross-torrent matching. Apply the additive 004 SQL on existing volumes, replay metadata to populate the auxiliary index, and use the file-detail links to find candidate matching files. See [adaptive compression and file matching](metadata/adaptive-crossfiles.md).

## Contract and durability

POST /v1/metadata/batch requires Authorization: Bearer token and JSON:

    {"version":1,"records":[{"infohash":"40 lowercase hex digits","raw_hex":"hex of original bencoded info dictionary","name_hex":"hex UTF-8 bytes from parser","size_bytes":123}]}

Max 128 records and 16 MiB request, max 2 MiB raw per record. The backend verifies hash, encoding, bounds and parses bounded bencode dictionaries and v1 file layouts. Complete BitTorrent semantic validation (including pieces) is still delegated to the authenticated libtorrent producer, so never expose ingestion to untrusted clients. Name/size are parsed producer attributes, not independently re-derived by the backend. The API does not expose raw objects or accept arbitrary URLs.

The exact bytes are hashed with SHA-256 and written under metadata/raw-v1/XX/YY/HASH.bencode.zst. This raw digest is NOT a classification-equivalence metadata_hash. Identical replay within one batch collapses; replay against the index skips object and row writes; conflicting raw digest for the same SHA-1 fails with 409. This assumes one backend writer, immutable records and no direct database writes. HTTP 200 occurs only after successful object and index operations. Failed index writes can leave orphan objects; retries reuse verified object checksum metadata, and a future reconciler must audit actual compressed bytes and collect only unreferenced objects after a retention window. Object-first then index is not a distributed transaction. ClickHouse FINAL provides logical replacement during background merges; physical write reduction is unmeasured. There is no permanent uniqueness constraint.

GET /v1/torrents?q=term&after=40hex&limit=100 is bearer-authenticated, ordered by infohash, returns NDJSON. Use last infohash as the next cursor. This is substring search, not GraphQL/Torznab parity. GET /metrics is bearer-authenticated and provides process-local counters, latency histograms, request bytes, errors and process CPU/peak RSS. VictoriaMetrics retains samples across service restarts. GET /healthz checks both index and S3 bucket access. Optional BACKEND_PORT defaults to 8080; S3_REGION defaults to us-east-1 (pre-provision buckets in non-default regions). Four worker threads and bounded request/response sizes limit concurrent memory; writes remain serialized within one process, and a busy writer responds with retryable 503. Dependency operations share a 90-second deadline, with a 45-second per-call cap. S3 calls use libcurl AWS Signature V4; the adapter requires raw-sha256 and raw-size metadata on existing objects. The compose publishes only the backend on loopback; storage services are on an internal network; the crawler does not receive storage credentials. Compose is development-only (internal HTTP and S3 bootstrap admin credentials); pre-provision bucket, scoped user permissions, TLS, backups and resource caps for production.

## Next implementation gates

- Build the C++ crawler and backend containers, run existing repo tests and new smoke test, add sanitizers and deterministic local DHT/metadata fixtures; measure efficiency rather than assume it.
- Replace in-memory crawler retry with durable bounded spool; add observability for observations (including unresolved hashes), drops, peer success, replay, object and index operations; run fault-injection tests.
- Integrate existing Go classifier, TMDB workflows, blocklist, import/reprocess and search semantics. Define canonicalization/classifier equivalence and versioning, store results separately from raw object identity.
- Add full GraphQL/Torznab/WebUI compatibility, file-list hydration, availability, migrations, backup/restore and shadow reconciliation. Do not switch production traffic or remove PostgreSQL until parity and measured benefit are established.

Current verification (2026-12-07): the new native ingestion/search backend was built locally with GCC 14.2, Boost 1.83, libcurl 8.10.1, OpenSSL 3.5.7 and Zstandard 1.5.7. CTest passed 2/2 (backend-self-test and backend-http-adapters). Local commands: cmake -S backend -B backend/build -DCMAKE_BUILD_TYPE=Release; cmake --build backend/build --parallel 2; ctest --test-dir backend/build --output-on-failure. The mock adapter tests do not establish ClickHouse/MinIO integration or full Bitmagnet behavior. The subsequent monitoring and Alpine changes have not been compiled or run here. Docker, live DHT/crawler compilation, real storage smoke tests, sanitizers, image size measurements and performance benchmarks remain outstanding. No throughput or write-amplification improvement is claimed. See original Phase 0 documents for baseline definitions. This work advances the requested C++/backend rewrite before the original baseline gate by explicit user direction; keep the experimental deployment separate.

Protocol/library references: https://libtorrent.org/reference-Session.html, https://libtorrent.org/reference-Alerts.html, https://libtorrent.org/reference-Torrent_Info.html, https://libtorrent.org/reference-Core.html, https://www.bittorrent.org/beps/bep_0051.html, https://clickhouse.com/docs/engines/table-engines/mergetree-family/replacingmergetree, https://curl.se/libcurl/c/CURLOPT_AWS_SIGV4.html, https://pkgs.alpinelinux.org/.
