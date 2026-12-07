# Versioned tokenized metadata index

## Representation
- A shared immutable dictionary (version 1) maps common exact words such as Movie, movie, 1080p, BluRay, x265, Subtitles and extensions/separators to one-byte IDs. Zero consumes the next literal string. Unrecognized or rare bytes stay literal; adjacent literals merge. No case folding or lossy rewriting. This dictionary is embedded in the binary and stored once in the ClickHouse rewrite_decode_v1 SQL function; it is not a dynamic global allocator. Changing IDs requires a new version, not editing v1. Some listed compounds (WEB-DL) split at punctuation, so their complete-word entry may not be used. No dictionary training has been performed yet.
- V2 stores a binary 20-byte SHA-1 and 32-byte SHA-256, instead of 40/64 ASCII hex bytes. The external API continues to return lowercase hexadecimal strings. The S3 key can be reconstructed from the SHA-256; it is not repeated in each index row.
- name_ids and name_literals encode the display title supplied by the crawler. The SQL name alias decodes on read, without a second stored text column. Invalid UTF-8 display names have already been sanitized by the existing API; exact original name bytes still exist in S3. Substring search decodes the title and retains existing cursor behavior. There is no full-text inverted index yet.
- Bencode is parsed with explicit nesting/node limits and duplicate-key rejection. Files preserve original path components (not a joined OS path), order and unsigned lengths. Path nodes reference parent IDs, with 0 as the root, deduplicating repeated prefix components within one torrent. Global word IDs are shared across torrents; directory-node IDs are scoped to a single torrent. The root torrent name for a multifile torrent remains in raw metadata/display title, not duplicated in every path. Single-file path stores original name. No paths are opened or extracted on disk. Optional alternate path.utf-8 fields, attributes, piece hashes and full bencode remain in the immutable S3 raw object, not all in the SQL index.
- ClickHouse RowBinary inserts the encoded columns atomically in the same row as the hashes and file arrays, retaining single-writer replay semantics. ZSTD(3) column codecs compress token streams and literals further. SQL constraints check version and parallel array lengths. No canonical semantic metadata hash or classifier reuse is implemented.
- File layouts are indexed for future hydration; public file-list API, global directory-tree deduplication, learned dictionaries, native inverted search indexes and shared Zstd dictionaries are follow-up work. The current title search may be slower because it decodes on query.

## Schema transition
The two init SQL files create both tables on an empty ClickHouse volume. Default INDEX_SCHEMA=v2. Startup refuses v2 if v1 contains any rows; it also refuses v1 if v2 contains any rows. No dual-writing, silent data loss, schema alteration or deletion. For an existing empty initialized database, apply 002-tokenized-schema.sql explicitly using an authorized ClickHouse client before restarting v2 (init scripts may not rerun). For nonempty v1, keep INDEX_SCHEMA=v1; plan an offline export of existing rows and verified S3 objects to a separate disposable v2 database/volume, reingest using preserved producer name and size, reconcile every infohash/digest/file count and query result, then switch only with approval. Back up the existing volume and image digests. Do not truncate v1 to bypass the guard. The v1 mode uses the stricter new parser as well; previously accepted malformed records might be rejected on replay.

## Tests and measurement
Build backend: CMake/CTest now includes metadata-codec tests (byte roundtrips including invalid UTF-8, separators, shared word IDs, nested directory references, malformed bencode, deterministic random bytes), backend self-test, and HTTP adapter test with independent RowBinary decoding. The codec test prints raw versus encoded sizes and Zstd sizes for a synthetic title stream. These are illustrative, not database size or representative benchmark results.

    docker compose build backend
    docker compose up -d
    python3 smoke.py

For a representative comparison, replay identical legal metadata corpora into separate v1/v2 volumes, then measure query latency, ingest rate, CPU, peak RSS, index/object growth and real physical writes. Use the same ClickHouse version, merge state, Zstd level and workload, and include file layout columns when comparing like-for-like (v1 does not store layouts). On the disposable DB:

    SELECT table, name, sum(data_compressed_bytes), sum(data_uncompressed_bytes)
    FROM system.parts_columns
    WHERE database = 'bitmagnet_rewrite' AND active
    GROUP BY table, name ORDER BY table, name;

Use system.parts bytes_on_disk separately for complete on-disk size. A word dictionary can increase overhead on unique text, and native Zstd may already compress recurring words extremely well. Do not claim savings without comparing. The fixed dictionary is a deliberately bounded first implementation; evaluate frequency-derived versions and column layout using real data. Original S3 metadata remains compressed exactly as before and is not tokenized, so infohashes remain valid.

Status: code and tests added; actual Docker/ClickHouse builds, SQL execution, migration and size/latency benchmarks have not been performed in this connector environment.
