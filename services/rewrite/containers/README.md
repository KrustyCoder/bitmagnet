# Container image optimization review

Scope: the experimental C++ rewrite stack only, seven services. The legacy root Dockerfile and deployment remain unchanged for rollback. No data migration or volume deletion is part of this change.

| Service | Previous image/base | Default after review | Rationale |
| --- | --- | --- | --- |
| backend | Debian Bookworm / slim | Alpine 3.24 | Native musl C++ build and runtime; copy stripped binary only; runtime libraries and trust store |
| crawler | Debian Bookworm / slim | Alpine 3.24 | Same release in both stages; packaged libtorrent 2.x and runtime-only dependencies |
| clickhouse | clickhouse/clickhouse-server:25.8 | clickhouse/clickhouse-server:25.8-alpine | Official Alpine variant of same version series; preserve entrypoint, health check, schema and volume |
| vector | timberio/vector:0.63.0-debian | timberio/vector:0.63.0-alpine | Official Alpine variant, same release; current Fluent forward / HTTP pipeline does not require journalctl |
| victoriametrics | victoriametrics/victoria-metrics:v1.157.0 | unchanged | Vendor image already uses Alpine; do not rebuild |
| victorialogs | victoriametrics/victoria-logs:v1.55.0 | unchanged | Vendor-managed minimal image; retain rather than repack |
| minio | required MINIO_IMAGE override | unchanged | Image not selected in repository; use a reviewed supported image by immutable digest, not arbitrary small repacks |

No custom database image; most ClickHouse image size is the server binary, so switching bases need not produce dramatic savings. Some MinIO vendor images use UBI micro; exact size depends on the selected reference. Vector has distroless variants, but choose the supported Alpine variant for now and retain shell-based troubleshooting. Alpine community packages must be reassessed at branch end of support.

## Implementation

- Both native Dockerfiles use one ALPINE_IMAGE argument (defaults to alpine:3.24) for matching build/runtime ABI; do not copy glibc binaries into musl.
- Build-only packages include CMake, GCC, Boost headers and Python tests (backend); final images install only dynamically linked runtime libraries and CA certificates via apk add --no-cache.
- Keep CMake Release optimization rather than optimize for smallest executable at the expense of crawler performance; strip unused symbol data after build/test. Do not use UPX or static-link every dependency solely for size.
- Backend runs its existing CTest suite in the builder and its self-test in the actual final stage under UID/GID 65532. Crawler supports --version to verify executable startup and dynamic linkage without live DHT or credentials.
- Build-context allowlists exclude local build output, credentials and unrelated files.
- Keep volume paths, API ports, logging, metrics, network isolation and application behavior intact. Existing database images can be selected with CLICKHOUSE_IMAGE and VECTOR_IMAGE if rollback is needed. Snapshot database volumes and record exact existing image digests before switching vendor variants; the 25.8 series tag is mutable and may resolve to a different patch release.
- Alpine base and vendor tags are versioned but not digest-pinned; supply reviewed digests for reproducibility. Build and verify each target architecture separately.

## Verify and measure

From services/rewrite with required Compose settings (including MINIO_IMAGE and tokens) configured:

    docker compose --profile crawler config --quiet
    docker compose --profile crawler build --pull backend crawler
    docker compose --profile crawler pull --ignore-buildable
    python3 containers/image-audit.py
    python3 containers/image-audit.py --json > image-sizes.json

The audit reports every service's locally resolved image ID, platform and logical size in bytes or MiB. Missing local images return nonzero. It does not expose credentials, pull images or run containers. Docker logical image sizes include shared layers per image; do not interpret their sum as actual unique disk usage. Use docker system df -v for shared/unique layer accounting and registry manifest sizes for compressed transfer size.

For before/after comparison, record the same-platform baseline images from the previous commit (d0ef9024bdd5e75cad480e8819e76ee460f44641) in a separate checkout with distinct Compose project/image tags, and compare the audit outputs. Use the same vendor release patch when comparing Alpine and non-Alpine variants. Avoid pulling unreviewed mutable tags against live data. The previous branch has no explicit image refs for locally built services; Compose labels or docker compose images can identify those existing images for a baseline.

Then run the isolated smoke tests:

    docker compose up --build -d
    python3 smoke.py
    python3 observability/smoke.py

The optional live crawler requires separately configured DHT_SEEDS. Check ClickHouse health/schema initialization, MinIO access, log delivery and metrics persistence after changes. Run real dependency integration tests and native performance checks on each deployment architecture before production cutover.

Current status: repository configuration and public package/image variant review only. Docker/Podman and Alpine apk are not available in the execution environment. Neither Alpine images nor the previous monitoring changes were built or run here; sizes and size savings remain unmeasured. No claim of compatibility, reduced CPU/RAM, or exact image-size gain until the above checks pass.

References:
- https://pkgs.alpinelinux.org/ (Alpine 3.24 package index; libtorrent-rasterbar-dev 2.0.11, Boost headers)
- https://hub.docker.com/r/clickhouse/clickhouse-server (official Alpine variant)
- https://vector.dev/docs/setup/installation/platforms/docker/ and https://hub.docker.com/r/timberio/vector/tags (Alpine variant)
- https://docs.victoriametrics.com/victoriametrics/ (Alpine base)
- https://docs.victoriametrics.com/victorialogs/changelog/ (vendor distroless transition)
