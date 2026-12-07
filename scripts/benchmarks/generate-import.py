#!/usr/bin/env python3
"""Deterministic synthetic Bitmagnet NDJSON import fixture; no network or disk writes."""
import argparse
import hashlib
import json
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--start", type=int, default=0)
    parser.add_argument("--count", type=int, default=10000)
    args = parser.parse_args()
    if args.start < 0 or args.count < 0:
        parser.error("start and count must be nonnegative")
    for number in range(args.start, args.start + args.count):
        key = f"bitmagnet-phase0-fixture-v1:{number}".encode("ascii")
        item = {
            "InfoHash": hashlib.sha256(key).hexdigest()[:40],
            "Source": "phase0-synthetic",
            "Name": f"Synthetic fixture {number:012d}.bin",
            "Size": 1024 + (number % 4096),
            "Private": False,
            "PublishedAt": "2020-01-01T00:00:00Z",
        }
        sys.stdout.write(json.dumps(item, separators=(",", ":"), sort_keys=True) + "\n")


if __name__ == "__main__":
    main()
