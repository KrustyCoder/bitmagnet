-- Versioned, immutable learned dictionaries. New snapshots do not rewrite old rows.
CREATE TABLE IF NOT EXISTS bitmagnet_rewrite.dictionary_versions
(
    dictionary_id FixedString(32),
    tokens Array(String) CODEC(ZSTD(3)),
    created_at DateTime64(6) DEFAULT now64(6),
    CONSTRAINT dictionary_bound CHECK length(tokens) BETWEEN 1 AND 255
)
ENGINE = ReplacingMergeTree
ORDER BY dictionary_id;

CREATE FUNCTION IF NOT EXISTS rewrite_decode_adaptive AS (ids, literals, dictionary) ->
    arrayStringConcat(arrayMap((id, literal_index) ->
        if(id = 0, arrayElement(literals, literal_index), arrayElement(dictionary,id)),
        ids, arrayCumSum(arrayMap(id -> toUInt32(id = 0), ids))));

CREATE TABLE IF NOT EXISTS bitmagnet_rewrite.torrents_v3
(
    infohash FixedString(20) CODEC(ZSTD(3)),
    raw_sha256 FixedString(32) CODEC(ZSTD(3)),
    size_bytes UInt64 CODEC(ZSTD(3)),
    raw_size UInt32 CODEC(ZSTD(3)),
    dictionary_id FixedString(32) CODEC(ZSTD(3)),
    name_ids Array(UInt8) CODEC(ZSTD(3)),
    name_literals Array(String) CODEC(ZSTD(3)),
    path_parent Array(UInt32) CODEC(ZSTD(3)),
    path_ids Array(Array(UInt8)) CODEC(ZSTD(3)),
    path_literals Array(Array(String)) CODEC(ZSTD(3)),
    file_node Array(UInt32) CODEC(ZSTD(3)),
    file_size Array(UInt64) CODEC(ZSTD(3)),
    CONSTRAINT path_array_lengths CHECK length(path_parent)=length(path_ids) AND length(path_ids)=length(path_literals),
    CONSTRAINT file_array_lengths CHECK length(file_node)=length(file_size)
)
ENGINE = ReplacingMergeTree ORDER BY infohash;

CREATE VIEW IF NOT EXISTS bitmagnet_rewrite.torrents_v3_read AS
SELECT t.infohash,t.raw_sha256,t.size_bytes,t.raw_size,t.dictionary_id,t.name_ids,t.name_literals,
       t.path_parent,t.path_ids,t.path_literals,t.file_node,t.file_size,
       d.tokens AS dictionary_tokens,
       rewrite_decode_adaptive(t.name_ids,t.name_literals,d.tokens) AS name
FROM (SELECT * FROM bitmagnet_rewrite.torrents_v3 FINAL) AS t
INNER JOIN (SELECT dictionary_id,tokens FROM bitmagnet_rewrite.dictionary_versions FINAL) AS d
ON t.dictionary_id=d.dictionary_id;

-- kind=0 is a completion marker; 1=name+size candidate; 2=isolated v1 piece sequence.
-- Binary SHA256 keys; immutable rows; FINAL/grouping/distinct tolerate retried writes.
CREATE TABLE IF NOT EXISTS bitmagnet_rewrite.file_match_keys
(
    kind UInt8,
    match_key FixedString(32),
    infohash FixedString(20),
    raw_sha256 FixedString(32),
    file_index UInt32 CODEC(ZSTD(3)),
    size_bytes UInt64 CODEC(ZSTD(3)),
    INDEX source_hash infohash TYPE bloom_filter(0.01) GRANULARITY 4,
    CONSTRAINT known_kind CHECK kind IN (0,1,2)
)
ENGINE = ReplacingMergeTree
ORDER BY (kind,match_key,infohash,raw_sha256,file_index);
