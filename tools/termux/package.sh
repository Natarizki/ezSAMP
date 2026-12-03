#!/data/data/com.termux/files/usr/bin/bash
# Package ezSAMP on-device (Termux) using native libraries built by GitHub Actions.
#
# Usage:
#   tools/termux/package.sh [native-dir] [output-apk]
#
# native-dir must contain libSAMPMOBILE.so, libSAMPArchive.so and libSCAnd.so
# (download the "ezsamp-native-arm64" artifact from the native workflow).
set -euo pipefail

cd "$(dirname "$0")/../.."

NATIVE_DIR="${1:-dist/native}"
OUT_APK="${2:-dist/ezsamp-debug.apk}"

for so in libSAMPMOBILE.so libSAMPArchive.so libSCAnd.so; do
    if [ ! -f "$NATIVE_DIR/$so" ]; then
        echo "missing $NATIVE_DIR/$so" >&2
        exit 1
    fi
    cp "$NATIVE_DIR/$so" "app/src/main/jniLibs/arm64-v8a/$so"
    llvm-strip --strip-unneeded "app/src/main/jniLibs/arm64-v8a/$so"
done

if [ ! -f app/src/main/jniLibs/arm64-v8a/libGTASA.so ]; then
    echo "missing app/src/main/jniLibs/arm64-v8a/libGTASA.so" >&2
    echo "run: python3 tools/engine/prepare_gtasa.py --apk <your GTA SA 2.10 APK>" >&2
    exit 1
fi

./gradlew :app:assembleDebug -PsampBuildNative=false --no-daemon

APK="build/app/outputs/apk/debug/ezsamp.apk"
if [ ! -f "$APK" ]; then
    APK="$(find build/app/outputs/apk/debug -name '*.apk' | head -n1)"
fi
mkdir -p "$(dirname "$OUT_APK")"
cp "$APK" "$OUT_APK"
echo "APK: $OUT_APK"
ls -lh "$OUT_APK"
