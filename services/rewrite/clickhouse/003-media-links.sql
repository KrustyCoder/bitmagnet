-- Additive, independent of v1/v2 torrent index. Manual confirmed associations only.
CREATE TABLE IF NOT EXISTS bitmagnet_rewrite.media_links
(
    infohash FixedString(20),
    kind LowCardinality(String),
    tmdb_id UInt32,
    title String CODEC(ZSTD(3)),
    release_date String,
    overview String CODEC(ZSTD(3)),
    poster String CODEC(ZSTD(3)),
    linked_at DateTime64(6) DEFAULT now64(6),
    CONSTRAINT known_kind CHECK kind IN ('movie','tv')
)
ENGINE = ReplacingMergeTree(linked_at)
ORDER BY infohash;
