-- Phase 0 PostgreSQL 16 snapshot; READ ONLY; run on isolated benchmark DB.
-- Save output with UTC timestamp, workload name and exact start/end boundaries.
BEGIN READ ONLY;
SELECT clock_timestamp() AS captured_at, current_database(), version(),
       pg_postmaster_start_time(), pg_current_wal_lsn() AS current_lsn;
SELECT wal_records, wal_fpi, wal_bytes, wal_buffers_full, stats_reset FROM pg_stat_wal;
SELECT datname, xact_commit, xact_rollback, blks_read, blks_hit,
       tup_inserted, tup_updated, tup_deleted, stats_reset
  FROM pg_stat_database WHERE datname = current_database();
SELECT pg_database_size(current_database()) AS database_bytes;
SELECT schemaname, relname, n_live_tup, n_dead_tup, n_tup_ins, n_tup_upd,
       n_tup_hot_upd, n_tup_del, vacuum_count, autovacuum_count,
       pg_relation_size(relid) AS heap_bytes,
       pg_indexes_size(relid) AS index_bytes,
       pg_total_relation_size(relid) AS total_bytes
  FROM pg_stat_user_tables ORDER BY total_bytes DESC, schemaname, relname;
SELECT status, count(*) FROM queue_jobs GROUP BY status ORDER BY status;
SELECT name, setting, unit FROM pg_settings
 WHERE name IN ('server_version','shared_buffers','work_mem','maintenance_work_mem',
                'wal_level','wal_compression','max_wal_size','checkpoint_timeout',
                'checkpoint_completion_target','fsync','synchronous_commit',
                'autovacuum','track_io_timing','max_connections')
 ORDER BY name;
COMMIT;
-- Exact per-fixture record reconciliation is a separate timed query outside
-- measured windows; avoid full-table count overhead in the snapshot.
