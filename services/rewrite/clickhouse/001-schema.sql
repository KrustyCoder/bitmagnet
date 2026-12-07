CREATE DATABASE IF NOT EXISTS bitmagnet_rewrite;

CREATE TABLE IF NOT EXISTS bitmagnet_rewrite.torrents
(
    infohash FixedString(40),
    raw_sha256 FixedString(64),
    name String,
    size_bytes UInt64,
    object_key String,
    raw_size UInt32
)
ENGINE = ReplacingMergeTree
ORDER BY infohash;

-- FINAL is required by the experimental query API for logical deduplication
-- after ambiguous/retried inserts. This is not a relational unique constraint.
-- No time partition: identical identities must be in the same partition.
