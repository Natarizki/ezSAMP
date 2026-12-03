#!/data/data/com.termux/files/usr/bin/bash
# Publish an ezSAMP build and point the in-app updater at it.
#
# Usage:
#   tools/update/publish_release.sh <apk> <versionName> <versionCode> [notes-en] [notes-zh]
#
# Creates (or updates) the GitHub release v<versionName> on this repository,
# uploads the APK as ezsamp-<versionName>.apk, rewrites update/latest.json with
# the download URL + SHA-256, and pushes that file to main. Every installed
# client then sees the update on its next silent check.
#
# Environment:
#   MIN_VERSION_CODE  optional minimum supported versionCode (forced update)
set -euo pipefail

cd "$(dirname "$0")/../.."

APK="${1:?usage: publish_release.sh <apk> <versionName> <versionCode> [notes-en] [notes-zh]}"
VERSION_NAME="${2:?missing versionName}"
VERSION_CODE="${3:?missing versionCode}"
NOTES_EN="${4:-ezSAMP ${VERSION_NAME}}"
NOTES_ZH="${5:-ezSAMP ${VERSION_NAME}}"
MIN_VERSION_CODE="${MIN_VERSION_CODE:-0}"

[ -f "$APK" ] || { echo "APK not found: $APK" >&2; exit 1; }
[[ "$VERSION_CODE" =~ ^[0-9]+$ ]] || { echo "versionCode must be numeric" >&2; exit 1; }

REPO="$(gh repo view --json nameWithOwner -q .nameWithOwner)"
TAG="v${VERSION_NAME}"
ASSET="ezsamp-${VERSION_NAME}.apk"

# Guard against publishing a build whose manifest disagrees with the binary.
GRADLE_NAME="$(sed -n 's/.*versionName "\([^"]*\)".*/\1/p' app/build.gradle | head -n1)"
GRADLE_CODE="$(sed -n 's/.*versionCode \([0-9]*\).*/\1/p' app/build.gradle | head -n1)"
if [ -n "$GRADLE_NAME" ] && [ "$GRADLE_NAME" != "$VERSION_NAME" ]; then
    echo "app/build.gradle versionName is '$GRADLE_NAME', expected '$VERSION_NAME'." >&2
    echo "Bump it first so the installed app reports the same version." >&2
    exit 1
fi
if [ -n "$GRADLE_CODE" ] && [ "$GRADLE_CODE" != "$VERSION_CODE" ]; then
    echo "app/build.gradle versionCode is '$GRADLE_CODE', expected '$VERSION_CODE'." >&2
    exit 1
fi

echo "[1/4] hashing $APK"
SHA="$(sha256sum "$APK" | cut -d' ' -f1)"
SIZE="$(stat -c %s "$APK")"
echo "      sha256=$SHA size=$SIZE"

echo "[2/4] uploading release $TAG"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
cp "$APK" "$TMP/$ASSET"
if gh release view "$TAG" --repo "$REPO" >/dev/null 2>&1; then
    gh release upload "$TAG" "$TMP/$ASSET" --repo "$REPO" --clobber
else
    gh release create "$TAG" "$TMP/$ASSET" \
        --repo "$REPO" \
        --title "ezSAMP ${VERSION_NAME}" \
        --notes "$NOTES_EN"
fi

APK_URL="https://github.com/${REPO}/releases/download/${TAG}/${ASSET}"

echo "[3/4] writing update/latest.json"
APK_URL="$APK_URL" VERSION_NAME="$VERSION_NAME" VERSION_CODE="$VERSION_CODE" \
MIN_VERSION_CODE="$MIN_VERSION_CODE" SIZE="$SIZE" SHA="$SHA" \
NOTES_EN="$NOTES_EN" NOTES_ZH="$NOTES_ZH" REPO="$REPO" \
python3 - <<'PY'
import json, os
data = {
    "schema": 1,
    "versionCode": int(os.environ["VERSION_CODE"]),
    "versionName": os.environ["VERSION_NAME"],
    "minVersionCode": int(os.environ["MIN_VERSION_CODE"]),
    "apkUrl": os.environ["APK_URL"],
    "sha256": os.environ["SHA"],
    "sizeBytes": int(os.environ["SIZE"]),
    "releasePageUrl": "https://github.com/%s/releases" % os.environ["REPO"],
    "changelogEn": os.environ["NOTES_EN"],
    "changelogZh": os.environ["NOTES_ZH"],
}
with open("update/latest.json", "w", encoding="utf-8") as f:
    json.dump(data, f, ensure_ascii=False, indent=2)
    f.write("\n")
print(json.dumps(data, ensure_ascii=False, indent=2))
PY

echo "[4/4] committing manifest"
git add update/latest.json
git -c user.name="${GIT_AUTHOR_NAME:-$(git config user.name || echo ezSAMP)}" \
    -c user.email="${GIT_AUTHOR_EMAIL:-$(git config user.email || echo noreply@github.com)}" \
    commit -m "release: ezSAMP ${VERSION_NAME} (${VERSION_CODE})"
git push origin HEAD

echo "DONE: https://github.com/${REPO}/releases/tag/${TAG}"
