#!/usr/bin/env python3
"""Synthetic metadata-only replay against the isolated rewrite backend."""
import hashlib
import json
import os
import urllib.request

base = os.environ.get("REWRITE_URL", "http://127.0.0.1:38080")
token = os.environ["INGEST_TOKEN"]
name = b"rewrite-synthetic-fixture"
piece = hashlib.sha1(b"x").digest()
raw = (b"d6:lengthi1e4:name" + str(len(name)).encode() + b":" + name
       + b"12:piece lengthi16384e6:pieces20:" + piece + b"e")
hash_ = hashlib.sha1(raw).hexdigest()
record = dict(infohash=hash_, raw_hex=raw.hex(), name_hex=name.hex(), size_bytes=1)
body = json.dumps(dict(version=1, records=[record, record])).encode()
headers = {"Authorization": "Bearer " + token, "Content-Type": "application/json"}

def post():
    request = urllib.request.Request(base + "/v1/metadata/batch", body, headers)
    with urllib.request.urlopen(request, timeout=120) as response:
        return json.load(response)

first, replay = post(), post()
assert first["inserted"] + first["already_present"] == 1, first
assert replay == {"inserted": 0, "already_present": 1}, replay
request = urllib.request.Request(base + "/v1/torrents?q=rewrite-synthetic-fixture", headers=headers)
with urllib.request.urlopen(request, timeout=30) as response:
    rows = [json.loads(line) for line in response if line.strip()]
assert len([r for r in rows if r["infohash"] == hash_]) == 1, rows
print("synthetic replay passed:", first, replay)
