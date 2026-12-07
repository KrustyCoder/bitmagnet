# ADR 0001 — Preserve current backend until measured baseline

Status: accepted as Phase 0 constraint from project plan; implementation/storage decisions deferred.

Context: a reported approximately 300x write amplification lacks its measurement definition. Static source analysis identifies duplicate paths, but also existing batch writes, bloom filters, local-first classification, shared content identity, query optimizations and observability.

Decision:
- Work only on verified user-owned fork pghaas98-gif/bitmagnet. Read/write only the fork after creation, never open upstream PRs, issues, comments, discussions, reviews or modify upstream settings. Both PR head and base must be within this fork; verify explicit repository and branch on every mutation. No automatic upstream sync.
- Phase 0 is documentation, baseline tooling and evidence. No production persistence or deployment edits. Keep PostgreSQL, Go crawler and API.
- Measure logical input, WAL, physical device writes and capacity independently. Establish repeatable dataset and test results. Treat 300x and below-5x as unverified/goal respectively, not facts.
- Phase 1 should reuse existing telemetry, establish versioned observation contract and idempotent retry semantics with bounded labels. Reconcile failure handling, freshness and queue durability.
- Future canonicalization must distinguish raw bytes, semantic equivalence, infohash and classifier context. Hashing exact received info bytes alone cannot demonstrate cross-infohash dedup. Imported incomplete metadata and torrent-specific hints must remain valid cases.
- Evaluate optimized PostgreSQL against ClickHouse with real search and update patterns. Raw object storage may preserve future original bytes, not recreate omitted past bytes. Test recoverability, parity, and TMDB asset usage rules before any new storage or image serving. No C crawler work until measured need and stable contract.

Consequences: Phase 0 remains open until tests, measurement and full mapping are verified. No storage engine choice has been finalized. No claimed performance improvement.
