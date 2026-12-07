# Rewrite observability

The Compose stack includes VictoriaMetrics single-node, VictoriaLogs single-node and Vector. Both databases use named persistent volumes. This is separate from application data in ClickHouse and S3. No legacy Go/production deployment changes.

## Defaults and access

| Setting | Default |
|---|---|
| Metrics scrape interval | 15 seconds |
| Metrics retention | 90 days (METRICS_RETENTION) |
| Log retention | 30 days (LOGS_RETENTION) |
| Log disk limit | 10 GB (LOGS_MAX_DISK_BYTES) |
| Vector disk buffer | 512 MiB |
| VictoriaMetrics UI | http://127.0.0.1:8428/vmui/ |
| VictoriaLogs UI | http://127.0.0.1:9428/select/vmui/ |

Set METRICS_TOKEN to a distinct random alphanumeric secret (32+ characters); e.g. openssl rand -hex 32. Do not reuse INGEST_TOKEN, commit either token or put tokens in logs. It authenticates only metrics. VictoriaMetrics substitutes the environment variable into its scrape configuration. Scrape targets and UIs are development-only; use authenticated TLS proxies for remote access. The scrape endpoint may contain internal details. ClickHouse metrics and MinIO cluster metrics are unauthed on the isolated storage network only, not host-published. VictoriaMetrics joins that network to scrape; do not attach untrusted containers. Override the reviewed image tags by digest for production. The crawler target will report down when the optional crawler profile is disabled.

## Time-series metrics

- Backend accepted records, replays, failed batches, committed raw input bytes; request counts, errors, request body bytes, duration histogram (ingest/search); CPU time and Linux peak RSS. The raw-byte counter is not physical bytes written.
- Crawler DHT samples, duplicate observations, probes, dropped candidates, metadata attempts/success/failures, acknowledged records/batches, raw metadata bytes and batch wire bytes, failed ingest attempts, active metadata, pending candidates/batch size and node frontier. Scraping is independent of blocking batch retries; gauges are snapshots, and pending queue gauges may be stale during a stalled batch.
- ClickHouse, MinIO, Vector and Victoria services self-metrics; scrape up and duration.

Examples (MetricsQL / PromQL):

    rate(bitmagnet_rewrite_inserted_total[5m])
    rate(bitmagnet_crawler_observations_total[5m])
    rate(bitmagnet_crawler_metadata_failures_total[5m])
    histogram_quantile(0.95,sum by (le,route)(rate(bitmagnet_rewrite_http_duration_seconds_bucket[5m])))
    up{job=~"backend|crawler|clickhouse|minio|vector"}
    rate(process_cpu_seconds_total{job=~"backend|crawler"}[5m])

Counters reset on restart; use rate/increase. No infohash/title/peer/URL/error text labels. HTTP counters include unsuccessful authentication; replays within one batch are collapsed before counting. CPU/peak RSS are not container total CPU/current RSS. Device writes, physical amplification, and full host/container metrics still require dedicated exporters/benchmark isolation.

## Structured logs

Docker Fluentd logging driver forwards backend and crawler stdout/stderr to Vector on Docker-host loopback port 24224. Vector normalizes JSON application messages, retains time/service/level/event/status/duration_ms/stage and selected numeric fields, and writes batched compressed NDJSON to VictoriaLogs. Service is the only stream field. No Docker socket or host log-directory access. The application emits ingest outcomes, storage dependency failure stage (index lookup/object write/index insert), search failures, crawler start/stop, retries, acknowledged batch and shutdown loss. Raw SQL, metadata, torrent names, peer addresses, authorization headers and request bodies are not emitted. Dependency-specific error diagnostics are deliberately generic; raw ClickHouse/MinIO container logs are excluded by default to avoid collecting sensitive SQL/credentials, while their numeric health/metrics are scraped. Inspect their bounded Docker logs locally for diagnosis. Logs from the other containers are not automatically shipped.

Examples (LogsQL):

    {service="backend"} level:error
    {service="backend"} event:ingest_dependency_failure stage:object_write
    {service="crawler"} event:batch_retry
    {service="crawler"} level:warn

Vector's persistent disk buffer protects queued events after flush; the Docker driver uses async/non-blocking bounded memory to avoid stalling crawling if logs fail. This is best-effort, not lossless audit logging: driver buffers may overflow, process crashes can lose unflushed logs, and retry can duplicate events. Monitor Vector metrics, storage space, scrape failures and log ingest errors. No log shipping loop. Docker logging forwards from the Docker daemon host (not container DNS); test on Docker Desktop/remote/rootless setups and change the address if necessary. Only publish Fluent forward and UIs on local loopback; the forward protocol here is unauthenticated. Prevent untrusted local access in production.

## Verification

    docker compose -f compose.yml config --quiet
    docker compose -f compose.yml up --build -d
    python3 smoke.py
    python3 observability/smoke.py

The second smoke checks persisted VictoriaMetrics samples and VictoriaLogs events via the real query APIs. Allow a scrape interval and buffered log delivery; it polls with bounded retries. Use disposable storage, check targets in /targets, and verify samples persist after restart without deleting volumes. The optional crawler must be started separately for live DHT metrics. Docker-based integration and both Victoria query checks have not been executed in the connector environment. The previous native backend tests are not proof of the new monitoring pipeline.

References: https://docs.victoriametrics.com/victoriametrics/single-server-victoriametrics/ ; https://docs.victoriametrics.com/victorialogs/data-ingestion/vector/ ; https://docs.docker.com/engine/logging/drivers/fluentd/ ; https://vector.dev/docs/reference/configuration/sources/fluent/
