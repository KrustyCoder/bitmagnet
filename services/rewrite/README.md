# Experimental C++ crawler and replacement backend

This is a new, independently deployable vertical slice on the user-owned fork. It implements BEP51 discovery, v1 metadata-only retrieval through libtorrent 2.x, batched ingestion, exact SHA-1 infohash verification, SHA-256 content addressing, Zstandard-compressed S3 objects, ClickHouse indexing, and a small read API. It does NOT yet replace the production application, GraphQL schema, WebUI, classifier or PostgreSQL migration path. No production service or schema was edited.

## Build and smoke test

Docker and a network-enabled build host are required. Select a reviewed MinIO-compatible image by immutable digest and review ClickHouse and base-image versions before any production use. Dependencies are not vendor-locked yet: the backend Dockerfile runs go mod tidy to generate the dependency checksums in its build environment. Commit verified go.sum and pin images before deploying. Crawler dependencies use Debian Bookworm libtorrent 2.0 and libcurl.

From this directory, in a disposable environment, set CLICKHOUSE_PASSWORD, S3_ACCESS_KEY, S3_SECRET_KEY, INGEST_TOKEN (32+ characters), MINIO_IMAGE (reviewed image) using local secret management. Do not commit credentials. Optional CLICKHOUSE_IMAGE overrides the default 25.8 tag.

    docker compose -f compose.yml up --build -d
    python3 smoke.py

The smoke test creates a tiny synthetic v1 info dictionary, verifies repeated submissions produce a single logical search result and check that replay does not perform an insert. Backend unit tests run during the Docker build. The crawler is disabled by default; no live DHT activity is necessary for the smoke test.

For a separate explicitly authorized network test, set DHT_SEEDS to comma-separated public IPv4:port addresses of reachable BEP51-capable nodes in a permitted network, then:

    docker compose -f compose.yml --profile crawler up --build crawler

No torrent payload downloads are requested; libtorrent upload_mode prevents piece requests, and stop_when_ready stops the transfer at the metadata boundary. Discovery samples are obtained by BEP51; one request per second and at most one per endpoint per process; discovered compact nodes expand a bounded frontier. A 32-torrent active limit, 1024 candidate queue, capped seen set, 2 MiB raw metadata limit and 8 MiB target batch bound memory. Frontier exhaustion requires restart or further scheduler work; this is not yet a full long-running DHT routing implementation. IPv6, rescrape, existing blocking policy and data parity are not implemented. The crawler retries a batch in memory on dependency outages, and halts visibly on permanent rejection. It does not yet have a crash-durable spool, graceful drain of all candidates, or a full metrics endpoint. Unacknowledged samples can be lost; do not treat it as a production crawler.

## Contract and durability

POST /v1/metadata/batch requires Authorization: Bearer token and JSON:

    {"version":1,"records":[{"infohash":"40 lowercase hex digits","raw_hex":"hex of original bencoded info dictionary","name_hex":"hex UTF-8 bytes from parser","size_bytes":123}]}

Max 128 records and 16 MiB request, max 2 MiB raw per record. The current backend verifies hash, encoding, bounds and top-level dictionary framing; complete bencode validation is delegated to the authenticated libtorrent producer, so never expose ingestion to untrusted clients. Name/size are parsed producer attributes, not independently re-derived by the backend. The API does not expose raw objects or accept arbitrary URLs.

The exact bytes are hashed with SHA-256 and written under metadata/raw-v1/XX/YY/HASH.bencode.zst. This raw digest is NOT a classification-equivalence metadata_hash. Identical replay within one batch collapses; replay against the index skips object and row writes; conflicting raw digest for the same SHA-1 fails with 409. This assumes one backend writer, immutable records and no direct database writes. HTTP 200 occurs only after successful object and index operations. Failed index writes can leave orphan objects; retries reuse verified object checksum metadata, and a future reconciler must audit actual compressed bytes and collect only unreferenced objects after a retention window. Object-first then index is not a distributed transaction. ClickHouse FINAL provides logical replacement during background merges; physical write reduction is unmeasured. There is no permanent uniqueness constraint.

GET /v1/torrents?q=term&after=40hex&limit=100 is bearer-authenticated, ordered by infohash, returns NDJSON. Use last infohash as the next cursor. This is substring search, not GraphQL/Torznab parity. GET /metrics is bearer-authenticated and provides simple process-local counters. GET /healthz checks the index, not object-store health. The compose publishes only the backend on loopback; storage services are on an internal network; the crawler does not receive storage credentials. Compose is development-only (internal HTTP and S3 bootstrap admin credentials); pre-provision bucket, scoped user permissions, TLS, backups and resource caps for production.

## Next implementation gates

- Build the C++ and Go containers, run existing repo tests and new smoke test, add sanitizers and deterministic local DHT/metadata fixtures; measure efficiency rather than assume it.
- Replace in-memory crawler retry with durable bounded spool; add observability for observations (including unresolved hashes), drops, peer success, replay, object and index operations; run fault-injection tests.
- Integrate existing Go classifier, TMDB workflows, blocklist, import/reprocess and search semantics. Define canonicalization/classifier equivalence and versioning, store results separately from raw object identity.
- Add full GraphQL/Torznab/WebUI compatibility, file-list hydration, availability, migrations, backup/restore and shadow reconciliation. Do not switch production traffic or remove PostgreSQL until parity and measured benefit are established.

Current verification: source implementation only. The execution environment cannot resolve GitHub for a local checkout, has no Docker/PostgreSQL and lacks libtorrent headers. No C++ build, Go dependency resolution, integration test, throughput or write-amplification measurements are claimed. See original Phase 0 documents for baseline definitions. This work advances the requested C++/backend rewrite before the original baseline gate by explicit user direction; keep the experimental deployment separate.

Protocol/library references: https://libtorrent.org/reference-Session.html, https://libtorrent.org/reference-Alerts.html, https://libtorrent.org/reference-Torrent_Info.html, https://libtorrent.org/reference-Core.html, https://www.bittorrent.org/beps/bep_0051.html, https://clickhouse.com/docs/engines/table-engines/mergetree-family/replacingmergetree, https://pkg.go.dev/github.com/minio/minio-go/v7.
