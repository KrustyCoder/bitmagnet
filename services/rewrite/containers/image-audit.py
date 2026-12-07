#!/usr/bin/env python3
"""Report local image sizes for the resolved seven-service rewrite Compose stack.

Does not pull images, start containers, inspect volumes or print resolved secrets.
Run after building/pulling images for the desired platform.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
EXPECTED = {"backend", "crawler", "clickhouse", "minio", "victoriametrics",
            "victorialogs", "vector"}


def run(args):
    # Compose config may contain credentials. Do not echo it or stderr.
    return subprocess.run(args, cwd=ROOT, text=True, capture_output=True, check=True).stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json", action="store_true", help="machine-readable report")
    args = parser.parse_args()
    try:
        config = json.loads(run(["docker", "compose", "-f", "compose.yml",
                                 "--profile", "crawler", "config", "--format", "json"]))
    except (OSError, ValueError, subprocess.CalledProcessError):
        print("Could not resolve Compose configuration. Check Docker and required environment variables.",
              file=sys.stderr)
        return 2
    services = config.get("services", {})
    if not EXPECTED.issubset(services):
        print("Expected services missing in resolved Compose configuration.", file=sys.stderr)
        return 2
    result = []
    for service in sorted(EXPECTED):
        ref = services[service].get("image")
        entry = {"service": service, "image": ref, "bytes": None, "platform": None, "id": None}
        if ref:
            try:
                image = json.loads(run(["docker", "image", "inspect", ref]))[0]
                entry.update(bytes=image["Size"], id=image["Id"],
                             platform=image["Os"] + "/" + image["Architecture"] +
                             (("/" + image["Variant"]) if image.get("Variant") else ""))
            except (OSError, ValueError, KeyError, IndexError, subprocess.CalledProcessError):
                pass
        result.append(entry)
    if args.json:
        print(json.dumps(result, indent=2))
    else:
        print(f"{'SERVICE':18} {'PLATFORM':17} {'SIZE (MiB)':>12} IMAGE")
        for r in result:
            size = f"{r['bytes']/1048576:.2f}" if r["bytes"] is not None else "not local"
            print(f"{r['service']:18} {r['platform'] or '-':17} {size:>12} {r['image']}")
        print("Sizes are Docker logical local image sizes; shared layers are counted per image.")
        print("Registry compressed transfer bytes and unique disk consumption are different.")
    return 0 if all(r["bytes"] is not None for r in result) else 1


if __name__ == "__main__":
    sys.exit(main())
