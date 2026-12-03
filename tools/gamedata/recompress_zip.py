#!/usr/bin/env python3
"""Recompress an existing game-data ZIP without changing its contents.

The pack produced by build_gamedata.py defaults to ZIP_STORED (fast build and
extraction), which makes the download ~2.1 GB even though most of it (DFF/COL
geometry and texture caches) deflates to 25-45%. This rewrites the same entry
list with DEFLATE, preserving names, order, timestamps and sizes, then verifies
the result with a full CRC pass.

Usage:
  python3 tools/gamedata/recompress_zip.py \
      --zip build/gamedata/gamedata-lite.zip \
      --out build/gamedata/gamedata-lite-deflate.zip \
      --level 6

The in-app installer uses ZipInputStream, so any entry order/compression that
Python's zipfile writes is accepted.
"""

import argparse
import os
import shutil
import sys
import time
import zipfile


def human(n):
    return "%.1f MiB" % (n / 2**20)


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument("--zip", required=True, help="source ZIP (stored or already compressed)")
    ap.add_argument("--out", required=True, help="output ZIP (must not be the source)")
    ap.add_argument("--level", type=int, default=6, choices=range(1, 10),
                    help="deflate level 1..9 (default 6; 9 is slower for ~1%% gain)")
    args = ap.parse_args()

    src = os.path.abspath(args.zip)
    dst = os.path.abspath(args.out)
    if src == dst:
        ap.error("--out must differ from --zip")
    if not os.path.isfile(src):
        ap.error("source not found: " + src)

    with zipfile.ZipFile(src) as zin:
        infos = zin.infolist()
        total = sum(i.file_size for i in infos)
        already = sum(i.compress_size for i in infos)
        print("source : %s (%s, %d entries)" % (src, human(os.path.getsize(src)), len(infos)))
        print("payload: %s raw, %s stored" % (human(total), human(already)))
        print("writing: %s (deflate level %d)" % (dst, args.level))

        tmp = dst + ".part"
        if os.path.exists(tmp):
            os.remove(tmp)

        started = time.time()
        done = 0
        last_report = 0.0

        try:
            with zipfile.ZipFile(
                tmp, "w", zipfile.ZIP_DEFLATED, allowZip64=True,
                compresslevel=args.level,
            ) as zout:
                for i, info in enumerate(infos, 1):
                    zi = zipfile.ZipInfo(info.filename, date_time=info.date_time)
                    zi.external_attr = info.external_attr
                    zi.internal_attr = info.internal_attr
                    zi.create_system = info.create_system
                    zi.comment = info.comment
                    zi.compress_type = zipfile.ZIP_DEFLATED

                    if info.is_dir():
                        zout.writestr(zi, b"")
                        continue

                    with zin.open(info) as fsrc, zout.open(zi, "w") as fdst:
                        while True:
                            buf = fsrc.read(4 << 20)
                            if not buf:
                                break
                            fdst.write(buf)
                            done += len(buf)
                            now = time.time()
                            if now - last_report >= 5:
                                last_report = now
                                speed = done / max(0.001, now - started)
                                eta = (total - done) / speed if speed else 0
                                print(
                                    "  %5.1f%%  %s  %s/s  ETA %02d:%02d  %s"
                                    % (
                                        100.0 * done / max(1, total),
                                        human(done),
                                        human(speed),
                                        int(eta // 60), int(eta % 60),
                                        info.filename,
                                    ),
                                    flush=True,
                                )
            os.replace(tmp, dst)
        except BaseException:
            if os.path.exists(tmp):
                os.remove(tmp)
            raise

        elapsed = time.time() - started
        new_size = os.path.getsize(dst)
        print()
        print("wrote  : %s in %02d:%02d" % (human(new_size), elapsed // 60, elapsed % 60))
        print("saved  : %s (%.1f%%)" % (
            human(os.path.getsize(src) - new_size),
            100.0 * (1 - new_size / os.path.getsize(src)),
        ))

        print("verify : comparing entry list and sizes")
        with zipfile.ZipFile(dst) as zout:
            if zout.namelist() != [i.filename for i in infos]:
                sys.exit("verify failed: entry list/order changed")
            for a, b in zip(zout.infolist(), infos):
                if a.file_size != b.file_size:
                    sys.exit("verify failed: size mismatch for " + a.filename)
            bad = zout.testzip()
            if bad:
                sys.exit("verify failed: CRC error in " + bad)
        print("verify : OK (all CRCs pass, %d entries, %s)" % (len(infos), human(total)))


if __name__ == "__main__":
    main()
