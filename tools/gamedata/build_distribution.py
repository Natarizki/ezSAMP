#!/usr/bin/env python3
"""Build a chunked game-data distribution (manifest.json + chunks) for the
in-app downloader.

The launcher's GamedataInstallerTask expects a manifest with this shape:

    {
      "schema": 1,
      "version": "lite-<digest>",
      "minClientVersionCode": 0,
      "game": {
        "label": "...", "required": true, "totalBytes": N,
        "packages": [{
          "id": "gamedata-lite", "label": "...",
          "bytes": N, "sha256": "<zip sha256>",
          "chunks": [{"index": 0, "url": "chunks/gamedata-lite/0000",
                      "bytes": N, "sha256": "<chunk sha256>"}]
        }]
      }
    }

Chunk URLs are resolved relative to the manifest URL, so uploading the whole
output directory under one prefix is enough.

Usage:
  # Recompress first if the pack was built with ZIP_STORED (the default):
  python3 tools/gamedata/recompress_zip.py \
      --zip build/gamedata/gamedata-lite.zip \
      --out build/gamedata/gamedata-lite-deflate.zip

  python3 tools/gamedata/build_distribution.py \
      --zip build/gamedata/gamedata-lite-deflate.zip \
      --out build/distribution \
      --chunk-mib 64

Then upload with tools/cloudflare/upload.sh.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import sys
import zipfile


def sha256_file(path, limit=None, hasher=None):
    h = hasher or hashlib.sha256()
    remaining = limit
    with open(path, "rb") as f:
        while True:
            want = 1 << 20
            if remaining is not None:
                if remaining <= 0:
                    break
                want = min(want, remaining)
            buf = f.read(want)
            if not buf:
                break
            h.update(buf)
            if remaining is not None:
                remaining -= len(buf)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--zip", required=True, help="game-data zip to publish")
    ap.add_argument("--out", required=True, help="output directory (must be empty or absent)")
    ap.add_argument("--chunk-mib", type=int, default=64, help="chunk size in MiB (default 64)")
    ap.add_argument("--group", default="game", choices=["game", "online"],
                    help="manifest group key (default game)")
    ap.add_argument("--package-id", default=None,
                    help="package id, safe path characters only (default: gamedata-lite)")
    ap.add_argument("--label", default=None, help="human-readable package label")
    ap.add_argument("--group-label", default=None, help="human-readable group label")
    ap.add_argument("--version", default=None,
                    help="data version string (default: derived from the zip sha256)")
    ap.add_argument("--min-client-version-code", type=int, default=0)
    ap.add_argument("--force", action="store_true", help="overwrite a non-empty output dir")
    args = ap.parse_args()

    if args.chunk_mib <= 0:
        ap.error("--chunk-mib must be positive")
    chunk_size = args.chunk_mib * 1024 * 1024

    src = os.path.abspath(args.zip)
    if not os.path.isfile(src):
        ap.error("zip not found: " + src)

    # ZIP_STORED packs are common (build_gamedata.py defaults to it) and make
    # the download ~2.7x larger, because most of the data is deflatable.
    try:
        with zipfile.ZipFile(src) as zf:
            files = [i for i in zf.infolist() if not i.is_dir()]
            if files and all(i.compress_type == zipfile.ZIP_STORED for i in files):
                print("warning: %s is stored uncompressed; recompress it first:" % src)
                print("  python3 tools/gamedata/recompress_zip.py --zip %s \\" % src)
                print("      --out %s.deflate.zip" % src)
    except zipfile.BadZipFile:
        ap.error("not a ZIP archive: " + src)

    package_id = args.package_id or "gamedata-lite"
    if not re.fullmatch(r"[A-Za-z0-9._-]+", package_id):
        ap.error("--package-id may only contain letters, digits, dot, underscore and dash")

    out = os.path.abspath(args.out)
    if os.path.exists(out) and os.listdir(out):
        if not args.force:
            ap.error("output directory is not empty (use --force): " + out)
        shutil.rmtree(out)

    chunk_dir = os.path.join(out, "chunks", package_id)
    os.makedirs(chunk_dir, exist_ok=True)

    total = os.path.getsize(src)
    whole = hashlib.sha256()
    chunks = []
    index = 0
    written = 0

    print(f"reading {src} ({total:,} bytes) in {args.chunk_mib} MiB chunks")
    with open(src, "rb") as fin:
        while True:
            data = fin.read(chunk_size)
            if not data:
                break
            whole.update(data)
            digest = hashlib.sha256(data).hexdigest()
            name = f"{index:04d}"
            path = os.path.join(chunk_dir, name)
            with open(path, "wb") as fout:
                fout.write(data)
            chunks.append({
                "index": index,
                "url": f"chunks/{package_id}/{name}",
                "bytes": len(data),
                "sha256": digest,
            })
            written += len(data)
            print(f"  [{index:>3}] {len(data):>10,} bytes  {digest[:16]}…")
            index += 1

    if written != total:
        sys.exit(f"internal error: read {written} of {total} bytes")
    zip_sha = whole.hexdigest()

    version = args.version or ("lite-" + zip_sha[:12])
    label = args.label or "GTA:SA + SA-MP data (lite)"
    group_label = args.group_label or "GTA:SA + SA-MP core data"

    manifest = {
        "schema": 1,
        "version": version,
        "minClientVersionCode": args.min_client_version_code,
        args.group: {
            "label": group_label,
            "required": True,
            "totalBytes": total,
            "packages": [{
                "id": package_id,
                "label": label,
                "bytes": total,
                "sha256": zip_sha,
                "chunks": chunks,
            }],
        },
    }

    manifest_path = os.path.join(out, "manifest.json")
    with open(manifest_path, "w", encoding="utf-8") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=2)
        f.write("\n")

    print()
    print(f"package sha256 : {zip_sha}")
    print(f"chunks         : {len(chunks)} x <= {args.chunk_mib} MiB")
    print(f"manifest       : {manifest_path}")
    print(f"version        : {version}")
    print()
    print("Upload the whole output directory under one HTTPS prefix, e.g. R2:")
    print(f"  tools/cloudflare/upload.sh {out} <bucket-name>")
    print("Then build the APK with:")
    print("  export SAMP_GAMEDATA_MANIFEST=https://<worker>/gamedata/manifest.json")


if __name__ == "__main__":
    main()
