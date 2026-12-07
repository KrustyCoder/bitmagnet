# Phase 0: Current backend architecture

Status: static reconnaissance complete for the paths below; runtime baseline and test gates remain open.
Scope: fork pghaas98-gif/bitmagnet, main at e31b30d7351c269dc801876f92ebc59d31fee545 (2026-05-21, fix: upgrade go-resty to fix TMDB). Parent identity was read from the fork's own repository metadata. No upstream repository API was called. Exact release tag was not established: the connector rejected the tags endpoint and local clone failed. The build Taskfile uses git describe --tags --always --dirty. Go directive: 1.23.6.

All line references are to the pinned baseline, not this documentation commit. To inspect any cited path use https://github.com/pghaas98-gif/bitmagnet/blob/e31b30d7351c269dc801876f92ebc59d31fee545/ followed by its path and #L<line>. This is a source review, not a measured profile.

## Data flow

```text
UDP DHT / routing table -> sampling / hash triage -> get peers
 -> TCP metadata request -> hash verification + bencode decode
 -> batched PostgreSQL torrent, file, source, optional pieces, queue rows
 -> scrape peer availability -> source upsert
 -> PostgreSQL queue -> Go classifier -> local content lookup / TMDB fallback
 -> content + torrent_contents + tags -> GraphQL / Torznab
 -> Angular WebUI; browser retrieves poster from TMDB CDN
HTTP NDJSON import -> buffered torrent/source/hint writes -> same processor queue
```

## Source map

| Concern | Path and baseline lines | Evidence |
| --- | --- | --- |
| Crawler workers | internal/dhtcrawler/crawler.go:61-78; internal/dhtcrawler/factory.go:78-118 | Concurrent stages; channels with batching, scaling and timeout settings. |
| Discovery | internal/dhtcrawler/sample_infohashes.go:27-57 | Samples infohashes, uses in-memory ignore filter, submits triage. |
| Triage | internal/dhtcrawler/infohash_triage.go:22-107 | Batch dedup, blocked filter, torrent/source lookup, fetch missing file metadata or rescrape stale/unknown availability; otherwise drop. |
| Metadata retrieval | internal/dhtcrawler/request_meta_info.go:13-58; internal/protocol/metainfo/metainforequester/requester.go:86-127,296-350 | Peer requests, banned metadata check, decoded Info sent to persistence. |
| Identity and parsing | internal/protocol/id.go:52-61,171-181; internal/protocol/metainfo/parse.go:12-22 | Current ID is 20 bytes; hash of received info bytes must equal infohash, then bencode decode. |
| Torrent persistence | internal/dhtcrawler/persist.go:20-148,150-212 | Dedup by infohash within batch, transform name, size, privacy, bounded files and optional pieces; transaction with queue jobs; then scrape. |
| Source persistence | internal/dhtcrawler/persist.go:218-269 | Batch dedup; upsert (info_hash, source), availability, published_at and updated_at. |
| Import API | internal/importer/httpserver/httpserver.go:49-146; internal/importer/importer.go:160-295 | NDJSON POST /import, buffered records and error reporting, existing torrents ignored but source and hint upserts; jobs created. Imported records have no full file info. |
| Queue | internal/processor/message.go:26-30; internal/processor/queue/handler.go:25-45; internal/queue/server/server.go:125-138,193-260 | Infohash job payload; handler calls Process; selects jobs with FOR UPDATE SKIP LOCKED, executes inside queue transaction and updates status, retries and ran_at; old jobs purged. |
| Classifier | internal/processor/processor.go:41-82,103-193 | Loads files, hints, sources and existing content; runs classifier per torrent; keeps matching hint when appropriate; republish failures. |
| Local-first / TMDB | internal/classifier/classifier.core.yml:65-102; internal/classifier/action_attach_local_content_by_search.go:26-42; internal/classifier/tmdb.go:11-102 | Local ID/search before configured TMDB fallback; external title search may be followed by details request. |
| Classification writes | internal/processor/persist.go:21-110; internal/processor/processor.go:195-233 | Dedups new content by ContentRef within batch; UpdateAll upserts content and torrent_contents; delete obsolete links; add tags; materialize size/count/availability/date and search vector. |
| Blocking | internal/blocking/manager.go:35-79,92-183; migrations/00020_bloom_filters_large_object.sql | Blocked torrent deletion and PostgreSQL large-object Bloom filter persistence. |
| Schema / DB | migrations/00001_init.sql:18-143; migrations/00017_ordering_fields.sql:4-14; migrations/00018_ordering_fields.sql:4-10; internal/database/gorm.go:28-45; internal/database/postgres/postgres.go:31-68 | PostgreSQL, GORM, pgx pool, relational tables, indexes, denormalized search ordering fields. Generated models reflect schema after migrations. |
| Search | internal/database/search/search_torrent_content.go:24-89; internal/database/query/query.go:38-95,134-245; internal/gql/gqlmodel/torrent_content.go:129-179 | Generic query with count, facets, sorting, hydration; budgeted count and alternative CTE strategy; inspect workload before replacing. |
| GraphQL / Torznab | internal/gql/httpserver/httpserver.go:47-85; internal/gql/resolvers/query.resolvers.go:93-114; internal/torznab/adapter/adapter.go:21-24 | /graphql, torrent/content/files resolver; Torznab uses same search abstraction without total count. |
| UI | webui/src/app/torrents/torrents-search.controller.ts:57-62,128-146; torrents-search.datasource.ts:129-143; torrent-files.datasource.ts:69-80 (same directory) | Search query variables with pagination; separate files query. |
| Response shape | graphql/queries/TorrentContentSearch.graphql:3-9; graphql/fragments/TorrentContent.graphql:4-35; graphql/fragments/Content.graphql:1-52 | Nested torrent, content, overview, attributes, collections, external links; payload trimming candidate. |
| Images | internal/tmdb/transformers.go:54-69,146-161; webui/src/app/torrents/torrent-content.component.html:2-6 | Poster/backdrop paths in content attributes; poster URL constructed directly against image.tmdb.org, w300. |
| Deployment | docker-compose.yml:4-82,88-190; internal/app/cmd/workercmd/command.go:21-40 | Example compose uses one Bitmagnet image with PostgreSQL 16 and optional VPN/observability; worker selection exists. Build from pinned source for benchmarks rather than mutable latest image. |
| Observability | internal/dhtcrawler/factory.go:52-57; internal/telemetry/httpserver/prometheus.go:18-30; internal/telemetry/httpserver/pprof.go:17-45 | Existing bitmagnet_dht_crawler_persisted_total counter by entity, /metrics and /debug/pprof endpoints. |
| Tests | Taskfile.yml:73-111; .github/workflows/checks.yml:32-87 | Go and Angular tests, Nix development env, Postgres migration/code generation check. |

## Existing ownership and metadata semantics

- torrents: info_hash primary key, name, size, private, timestamps, file status and count (internal/model/torrents.gen.go:17-31).
- torrent_files: per-infohash file index and paths; original schema has unique (info_hash,index) (migrations/00001_init.sql:65-78). SaveFilesThreshold defaults to 100; savePieces defaults false; rescrape threshold 30 days; scaling factor 10 (internal/dhtcrawler/config.go:27-35). Persistence retains up to threshold and records over-threshold status; do not infer missing paths or count.
- Raw BEP metadata info bytes are assembled and validated transiently in requester and parse functions. DHT persistence receives parsed Info, not full original bencoded bytes or a .torrent file. Optional pieces are only one component of the original data. No raw object persistence or metadata_hash in reviewed torrent model/path; original bytes cannot generally be recovered from bounded parsed rows.
- torrent_contents is a per-torrent classification/search record. InferID includes infohash, type, source and content ID (internal/model/torrent_contents.go:10-29). It also copies source availability and size/count; search vector includes infohash, torrent name and file search strings (lines 66-105).
- content is already keyed by (type,source,id) (internal/model/content.gen.go:17-33). Reuse this identity instead of duplicating whole TMDB records. Image attributes store source paths, not image bytes in the traced path. Browser direct CDN access was verified for poster; other asset paths are not exhaustively audited.
- Import hints, existing matches, workflow flags, file completeness, and torrent-specific inputs affect classification. Same file list alone is not proof of equivalent classification. Keep infohash identity, exact raw-object digest and versioned classification-equivalence key separate; validate before any reuse. Preserve explicit rematch and delete/block behavior.

## Write amplification: observations versus hypotheses

| Source | Confirmed code behavior | Hypothesis requiring measurement |
| --- | --- | --- |
| DHT torrent conflict | persist.go:99-108 sets name, file status/count and updated_at on conflict | Repeated metadata refresh creates row versions/WAL even for equivalent payload. Measure duplicate retrieval rate; existing triage avoids many repeats. |
| Availability scrape | persist.go:241-261 updates source availability and timestamp on conflict | Indexed availability and timestamp updates cause churn; timestamp has freshness semantics, cannot simply discard it. |
| Import | importer.go:220-254 uses UpdateAll on source/hints and always creates a job per buffered group | Replay may repeatedly update associations and reclassify; test import ID and published_at semantics. |
| Processor | processor/persist.go:59-95 upserts classification and new content; processor.go:195-231 computes denormalized fields and TSV | Reprocessing unchanged classification can increase row versions and index work; inspect generated SQL and association writes before attributing volume. |
| Queue | queue/server/server.go:125-138,193-260 updates status/retries and purges jobs | Queue table churn, WAL, vacuum and lock duration may matter. |
| Files/pieces | persist.go:111-129,171-194 writes per-file rows and optional piece bytes | Large file lists and pieces may dominate unique torrent storage; conflict-do-nothing is not a guarantee of zero write cost. |
| Blocked hashes | blocking/manager.go:92-183 deletes torrent rows and persists Bloom filter via large object | Large-object writes and cascades may contribute during block-heavy workloads. |
| Search | migration 17/18 fields/indexes, torrent_contents TSV, nested GraphQL selections | Write/storage cost versus read benefit; facets, count, hydration and payload size may be latency drivers. |

No 300x value is established. Its numerator, denominator, measurement scope, hardware, interval and workload were not supplied. No component is ranked by actual bytes yet. Additional mutation/admin/reprocessing/metrics paths remain to be exhaustively traced. The persisted counter counts entities submitted in successful batches, not unique rows or physical writes.

## Next smallest safe change (proposed PR 2, only after baseline gate)

1. Reuse Prometheus registry and pprof, add bounded operation/outcome counters and latency histograms around triage, metadata request, DB batch commit, classifier, TMDB requests, queue and search. Distinguish attempts from successful commits and rows affected; count logical payload bytes explicitly.
2. Expose batch size, queue delay, retry and failed-batch counters. Add unit tests around metrics and labels; no torrent IDs, raw names, titles or arbitrary errors in labels/logs.
3. Define versioned observation contract and adapter to the current Go path, preserving ordering/backpressure and observed versus fetched identity. Add replay and failure tests before any production change.
4. Only then measure no-op upsert avoidance, scrape freshness policy, import replay and classifier reuse separately. Keep Postgres, current API and WebUI unchanged; do not add services yet.

## Remaining Phase 0 gates

Local clone failed with DNS resolution error; Go exists but Docker and psql are absent. No Go/Angular tests or DB/crawler workload could run. Read-only static analysis is not a substitute for regression tests or measured baselines. See docs/benchmarks/baseline.md and docs/architecture/decisions/0001-measure-before-migration.md.
