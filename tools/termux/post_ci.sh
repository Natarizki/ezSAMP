#!/data/data/com.termux/files/usr/bin/bash
# Wait for the latest native workflow, then package and open the installer.
set -euo pipefail
cd "$(dirname "$0")/../.."

RUN_ID="${1:?usage: post_ci.sh <run-id>}"
REPO="Natarizki/ezSAMP"

echo "[1/6] waiting for native run $RUN_ID"
gh run watch "$RUN_ID" --repo "$REPO" --exit-status --interval 15

echo "[2/6] downloading artifact"
rm -rf dist/native-final
mkdir -p dist/native-final
gh run download "$RUN_ID" --repo "$REPO" --name ezsamp-native-arm64 --dir dist/native-final

echo "[3/6] stripping debug symbols"
for so in libSAMPMOBILE.so libSAMPArchive.so libSCAnd.so libc++_shared.so; do
    [ -f "dist/native-final/$so" ] || continue
    llvm-strip --strip-unneeded "dist/native-final/$so"
done

echo "[4/6] packaging APK"
tools/termux/package.sh dist/native-final dist/ezsamp-debug.apk

echo "[5/6] copying to Downloads"
cp dist/ezsamp-debug.apk /storage/emulated/0/Download/ezsamp-debug.apk
ls -lh /storage/emulated/0/Download/ezsamp-debug.apk

echo "[6/6] opening installer"
termux-open --view /storage/emulated/0/Download/ezsamp-debug.apk
echo "DONE"
