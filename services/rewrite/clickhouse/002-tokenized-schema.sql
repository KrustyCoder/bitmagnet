-- Immutable dictionary v1; maintain identical IDs in backend/metadata.hpp.
-- If extending, create a NEW function and encoding version, never reorder v1.
CREATE FUNCTION IF NOT EXISTS rewrite_decode_v1 AS (ids, literals) ->
    arrayStringConcat(arrayMap((id, literal_index) ->
        if(id = 0, arrayElement(literals, literal_index),
           arrayElement(['Movie','movie','MOVIE','Movies','movies','Season','season','Episode','episode','Subtitles','subtitles','Subs','subs','Sample','sample','English','Dutch','German','French','Spanish','1080p','720p','2160p','480p','BluRay','BLURAY','bluray','WEB','WEBRip','WEB-DL','HDR','HDR10','DV','HEVC','AVC','x264','x265','H264','H265','AAC','AC3','DTS','FLAC','Atmos','REMUX','Remux','REPACK','PROPER','MULTI','Dual','Audio','audio','Video','video','Complete','complete','Collection','collection','Disc','disc','Bonus','Extras','extras','mkv','mp4','avi','srt','ass','nfo','txt','jpg','png','zip','rar','pdf','mp3','flac','iso','epub','README','readme','.','_','-',' ','(',')','[',']','/'], id)),
        ids, arrayCumSum(arrayMap(id -> toUInt32(id = 0), ids))));

CREATE TABLE IF NOT EXISTS bitmagnet_rewrite.torrents_v2
(
    infohash FixedString(20) CODEC(ZSTD(3)),
    raw_sha256 FixedString(32) CODEC(ZSTD(3)),
    size_bytes UInt64 CODEC(ZSTD(3)),
    raw_size UInt32 CODEC(ZSTD(3)),
    encoding_version UInt8,
    name_ids Array(UInt8) CODEC(ZSTD(3)),
    name_literals Array(String) CODEC(ZSTD(3)),
    path_parent Array(UInt32) CODEC(ZSTD(3)),
    path_ids Array(Array(UInt8)) CODEC(ZSTD(3)),
    path_literals Array(Array(String)) CODEC(ZSTD(3)),
    file_node Array(UInt32) CODEC(ZSTD(3)),
    file_size Array(UInt64) CODEC(ZSTD(3)),
    name String ALIAS rewrite_decode_v1(name_ids, name_literals),
    CONSTRAINT known_encoding CHECK encoding_version = 1,
    CONSTRAINT path_array_lengths CHECK length(path_parent) = length(path_ids) AND length(path_ids) = length(path_literals),
    CONSTRAINT file_array_lengths CHECK length(file_node) = length(file_size)
)
ENGINE = ReplacingMergeTree
ORDER BY infohash;
