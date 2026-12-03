#!/data/data/com.termux/files/usr/bin/bash
# Upload a generated distribution (manifest.json + chunks/) to an R2 bucket.
#
# Usage:
#   tools/cloudflare/upload.sh <distribution-dir> [bucket]
#
# Requires wrangler auth first:  npx wrangler login
# or:                           export CLOUDFLARE_API_TOKEN=...
#
# Chunks are uploaded first and manifest.json last, so a client can never see a
# manifest that points at a chunk which has not landed yet.
set -euo pipefail

DIST="${1:?usage: upload.sh <distribution-dir> [bucket]}"
BUCKET="${2:-ezsamp-gamedata}"

DIST="$(cd "$DIST" && pwd)"
[ -f "$DIST/manifest.json" ] || { echo "missing $DIST/manifest.json" >&2; exit 1; }
[ -d "$DIST/chunks" ] || { echo "missing $DIST/chunks" >&2; exit 1; }

if command -v wrangler >/dev/null 2>&1; then
    WR=(wrangler)
else
    WR=(npx --yes wrangler)
fi

put() {
    local key="$1" file="$2" type="$3"
    echo "  -> $key"
    "${WR[@]}" r2 object put "$BUCKET/$key" --file="$file" --content-type="$type" --remote
}

echo "[1/2] uploading chunks"
find "$DIST/chunks" -type f | sort | while IFS= read -r f; do
    rel="${f#"$DIST"/}"
    put "gamedata/$rel" "$f" "application/octet-stream"
done

echo "[2/2] uploading manifest"
put "gamedata/manifest.json" "$DIST/manifest.json" "application/json"

echo "DONE: $BUCKET/gamedata/manifest.json"
