#!/usr/bin/env python3
"""Verify data is actually stored by both Victoria services after smoke.py."""
import json
import os
import time
import urllib.parse
import urllib.request
import urllib.error

VM = os.getenv("VM_URL", "http://127.0.0.1:8428")
VL = os.getenv("VL_URL", "http://127.0.0.1:9428")

def read(url, args):
    with urllib.request.urlopen(url + "?" + urllib.parse.urlencode(args), timeout=5) as r:
        return r.read()

def verify():
    m = json.loads(read(VM + "/api/v1/query", {
        "query": 'bitmagnet_rewrite_replayed_total{job="backend"} >= 1'
    }))
    if not m.get("data", {}).get("result"):
        return False
    data = read(VL + "/select/logsql/query", {
        "query": '{service="backend"} event:ingest_batch status:200',
        "limit": 1,
    })
    return any(json.loads(line).get("event") == "ingest_batch" for line in data.splitlines() if line.strip())

for _ in range(45):
    try:
        if verify():
            print("VictoriaMetrics time series and VictoriaLogs application event verified")
            break
    except (OSError, ValueError):
        pass
    time.sleep(2)
else:
    raise SystemExit("metrics/logs not found: check VM targets, Vector and log forwarding")
