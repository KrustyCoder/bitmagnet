# Phase 0 baseline protocol — NOT MEASURED

Baseline revision: e31b30d7351c269dc801876f92ebc59d31fee545. Scope: isolated disposable environment, fork only. No production data, credentials, public DHT traffic or real TMDB requests needed for synthetic replay. Real-world validation is a separate approved test.

## Status

| Gate | Result |
| --- | --- |
| Pinned source inspection | Completed for mapped paths |
| Exact release tag | Unknown (fork tags endpoint rejected; checkout unavailable) |
| Go tests | Not run |
| Angular tests | Not run |
| PostgreSQL migration/integration checks | Not run |
| Synthetic import / duplicate replay | Not run |
| Crawler/metadata fixture run | Not run; harness still needed |
| Query / browser latency | Not measured |
| WAL / device writes | Not measured |
| Reported 300x amplification | Unverified; measurement definition missing |

The environment has Go but cannot resolve github.com for git clone; Docker and psql were not on PATH. The connector can read and write fork files but is not a general shell or database runner. Do not mark the baseline complete until results are recorded.

## Reproduction prerequisites

On a disposable benchmark host with Go 1.23.6 or the repository Nix environment, Node dependencies, Chromium, PostgreSQL 16 and Docker if needed:

```sh
git clone https://github.com/pghaas98-gif/bitmagnet.git bitmagnet-baseline
cd bitmagnet-baseline
git checkout --detach e31b30d7351c269dc801876f92ebc59d31fee545
git rev-parse HEAD
git describe --tags --always --dirty
nix develop --command task install-webui
nix develop --command task test
```

If using system tooling instead, the Taskfile defines task test-go as go test -v ./... and task test-webui as npm test with CHROME_BIN=chromium; task migrate runs go run ./internal/dev migrate up. Match .github/workflows/checks.yml, including generated-code checks. Record stdout/stderr, exit status, test count, duration and tool versions. Build the WebUI (task build-webui) and app (task build); never benchmark the compose example's mutable latest image as a proxy for this revision. Use unique named disposable volumes and loopback-only ports; configure via repository settings, not production credentials. Verify worker keys and disable DHT for import-only tests. Keep external TMDB disabled in synthetic import tests; for enrichment use a deterministic fake or controlled stub and record how it was configured.

## Workloads

A. Import-only baseline: generate 10,000 synthetic unique infohashes, then replay the identical bytes; separately test a mixed dataset of 10,000 new + 10,000 duplicates. The fixture generator on this branch is a starting point for the existing NDJSON importer (not DHT metadata). Preserve the same X-Import-Id on exact replay. Run against an isolated empty database, drain queue and wait for counters to settle, capture baseline and after-state at each boundary. Preserve input file hashes and exact logical byte totals. A successful HTTP response alone is not a durability guarantee; check response body, DB identities, job statuses and errors.

B. Metadata/DHT baseline: construct deterministic BEP metadata fixtures with verified infohashes, 1, 10, 100, 101 and 1000 files, different piece counts, malformed and incomplete cases, and repeated observations (0%, 50%, 90% duplicates). Replay against a local test peer/fixture transport with same scheduling and config; harness and ground-truth counters are not yet implemented. Capture exact wire metadata byte totals and unique raw hashes. Canonical metadata equivalence rates are unavailable until canonicalization rules exist; do not conflate raw hashes with canonical metadata_hash. Separately test scrape-only updates, with changed and unchanged availability and stale/fresh timestamps.

C. Classification: use stable synthetic corpus plus deterministic mocked TMDB search/detail replies, including unmatched, retryable and rematch cases. Count processor attempts per infohash, external request types, local matches, queue latency, failures, retries. Until stub exists, do not claim a TMDB-per-metadata-hash measurement.

D. Search: retain a fixed DB snapshot for 10k, 100k and, if resources allow, 1m logical torrents. Use captured GraphQL request bodies from UI search, facets, detail, files and Torznab requests; sample common, rare, nonexistent terms and filtering/sorting, including deep pages. Capture results/IDs, bytes, p50/p95/p99 and error rate. Repeat with concurrency 1, 8, 32, warm and cold cache noted, idle and concurrent ingestion. Capture browser network waterfall, initial page load, search interaction and rendering timings separately. Compare query plans with EXPLAIN (ANALYZE, BUFFERS) only on disposable DB for read-only SELECT; do not run write plans on production.

For each workload: warm up 60s where appropriate; run three independent repetitions with clean/restored snapshots for writes; use fixed input, configuration and 5-minute steady windows for concurrent query workloads, and report actual elapsed times for finite replay. Record median, range and outliers. Record host CPU/RAM, disk model/filesystem/device, Docker/OS versions, DB configuration, workers, cache, checkpoint/autovacuum conditions, and whether metrics include other workloads.

## Import fixture example

Run the generator from the Phase 0 branch (the application checkout above stays pinned):

```sh
python3 scripts/benchmarks/generate-import.py --start 0 --count 10000 > unique.ndjson
python3 scripts/benchmarks/generate-import.py --start 0 --count 10000 > replay.ndjson
python3 scripts/benchmarks/generate-import.py --start 10000 --count 10000 > new.ndjson
cat unique.ndjson new.ndjson > mixed.ndjson
sha256sum unique.ndjson replay.ndjson new.ndjson mixed.ndjson
wc -lc unique.ndjson replay.ndjson new.ndjson mixed.ndjson
```

The importer accepts newline-delimited JSON via POST /import (internal/importer/httpserver/httpserver.go:55-146) with X-Import-Id and protocol.ID hex decoding. Verify one record first on a separate disposable instance. With the isolated server running and the SQL snapshots below:

```sh
curl --fail-with-body --silent --show-error \
  -H 'Content-Type: application/x-ndjson' \
  -H 'X-Import-Id: phase0-seed-v1' \
  --data-binary @unique.ndjson http://127.0.0.1:3333/import > import-first.txt
curl --fail-with-body --silent --show-error \
  -H 'Content-Type: application/x-ndjson' \
  -H 'X-Import-Id: phase0-seed-v1' \
  --data-binary @replay.ndjson http://127.0.0.1:3333/import > import-replay.txt
```

Measure each import separately; drain between requests and check queue failures, logical record counts, and full response text. The importer may report progress before a final failure; inspect logs too. In the seeded replay expect 10,000 distinct synthetic infohashes (verify rather than assume). Do not use the generated synthetic fixture as a valid downloadable torrent or a metadata dedup test.

## Measurement boundaries

Before and after each window, on the benchmark DB, run scripts/benchmarks/postgres-snapshot.sql from this branch via psql -X -v ON_ERROR_STOP=1 -f <path>. These read-only queries report database size, WAL bytes, LSN, transaction counts, per-table row stats/index sizes, queue outcomes and relevant settings. Save raw results; no stats reset is necessary. Counters may lag; let workload/transactions quiesce and check stats_reset timestamps. WAL is cluster-wide: isolate DB and measure idle background. pg_stat_wal.wal_bytes delta and pg_wal_lsn_diff of same-timeline LSNs are related but not identical. Neither is device writes. Disk sector-write deltas from /sys/class/block/<device>/stat or iostat on a dedicated Linux device (sectors reported in 512-byte units) include OS, WAL, data and background work; do not sum overlapping partitions/devices. Save start/end raw counters and device mapping; include post-window checkpoint/flush measurements separately where relevant. pg_database_size delta is capacity growth, not bytes written.

Define independently:
- Logical input bytes: exact accepted NDJSON payload bytes including line delimiters for import; exact received validated info byte lengths for metadata workload, with both total and unique bytes reported. For actual per-DB-operation application write bytes use separately instrumented serialization accounting. Do not treat imported file size as metadata bytes.
- WAL amplification = delta wal_bytes / logical input bytes in same window; cluster scope and background contribution stated.
- Device amplification = device bytes written / same logical input denominator; scope stated.
- Unique-record amplification may use unique input bytes; report separately, undefined when unique bytes = zero.
- Throughput = counted events / elapsed seconds (observations, unique infohashes, valid metadata, committed rows and jobs are separate).
- CPU and RAM = sampled process/container stats; record peak and average. Query/ingestion latency = wall-clock end-to-end distribution, with server timings separately. Capture /metrics at boundaries, noting existing persisted_total is submitted entities after successful batch, not distinct inserts.
- DB size and index sizes = before and after plus per logical record.
- Error/drop ratio = counted errors or lost acknowledged IDs / attempts, with reconciliation.
- TMDB requests per unique canonical hash and unique canonical hashes/s remain NOT AVAILABLE before canonicalization/instrumentation; use per-infohash and raw digest where applicable, labeled as such.

## Result sheet (fill from actual runs)

| Metric | A unique | A replay | B DHT | C enrichment | D query |
| --- | --- | --- | --- | --- | --- |
| Duration, input bytes, unique count | N/M | N/M | N/M | N/M | N/M |
| Observations/s, unique infohash/s, metadata success | N/M | N/M | N/M | N/M | N/M |
| Duplicate ratio | N/M | N/M | N/M | N/M | N/M |
| Canonical hashes/s, TMDB calls/canonical hash | N/A | N/A | N/A | N/A | N/A |
| WAL bytes/s, WAL amplification | N/M | N/M | N/M | N/M | N/M |
| Physical bytes/s, physical amplification | N/M | N/M | N/M | N/M | N/M |
| CPU/RSS, table/index size | N/M | N/M | N/M | N/M | N/M |
| Ingest/query p50/p95/p99 | N/M | N/M | N/M | N/M | N/M |
| WebUI initial load and search | N/A | N/A | N/A | N/A | N/M |
| Error, loss, job failure rate | N/M | N/M | N/M | N/M | N/M |

N/M = not measured; N/A = not applicable or not yet available. Record raw evidence with workload hashes and environment. No numeric improvement claim or cutover until baseline and tests pass.
