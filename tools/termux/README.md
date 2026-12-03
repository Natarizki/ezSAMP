# On-device packaging (Termux)

ezSAMP can be packaged on an arm64 Android device without a PC. The heavy native
build runs in GitHub Actions; Termux only assembles, dexes and signs the APK.

## One-time setup

```bash
pkg install openjdk-21 aapt2 zipalign apksigner llvm unzip
```

Install a minimal Android SDK layout (no SDK manager needed):

```bash
mkdir -p ~/android-sdk/{platforms,build-tools,licenses}
# android.jar (API 35)
curl -L https://dl.google.com/android/repository/platform-35_r02.zip -o /tmp/platform-35.zip
unzip -q /tmp/platform-35.zip -d /tmp/p35
mv /tmp/p35/android-35 ~/android-sdk/platforms/
# build-tools 35 (only source.properties and Java tools are used)
curl -L https://dl.google.com/android/repository/build-tools_r35_linux.zip -o /tmp/bt35.zip
unzip -q /tmp/bt35.zip -d /tmp/bt
mv /tmp/bt/android-15 ~/android-sdk/build-tools/35.0.0
ln -sf "$PREFIX/bin/aapt2"   ~/android-sdk/build-tools/35.0.0/aapt2
ln -sf "$PREFIX/bin/zipalign" ~/android-sdk/build-tools/35.0.0/zipalign
echo "24333f8a63b6825ea9c5514f83c2829b004d1fee" > ~/android-sdk/licenses/android-sdk-license
```

Point Gradle at it in `~/.gradle/gradle.properties`:

```properties
android.aapt2FromMavenOverride=/data/data/com.termux/files/usr/bin/aapt2
```

and create `local.properties` in the repo:

```properties
sdk.dir=/data/data/com.termux/files/home/android-sdk
```

## Every build

```bash
# 1. Download the arm64 artifact from the "native" workflow
gh run download --repo Natarizki/ezSAMP --name ezsamp-native-arm64 --dir dist/native

# 2. Extract your own GTA:SA v2.10 runtime (once per APK update)
python3 tools/engine/prepare_gtasa.py --apk /path/to/gtasa_2.10.apk

# 3. Build the APK
tools/termux/package.sh
# -> dist/ezsamp-debug.apk
```

The script strips debug symbols from the CI libraries, copies them into
`app/src/main/jniLibs/arm64-v8a/`, and runs Gradle with `-PsampBuildNative=false`
so the NDK is not required on the device.

## Game data

```bash
python3 tools/gamedata/build_gamedata.py \
  --gtasa /path/to/gtasa/files \
  --pc-samp /path/to/pc-samp-install \
  --out build/gamedata/gamedata-lite.zip
```

Import the resulting zip in the launcher under **Settings → File Verification →
Local Import**. Game data and `libGTASA.so` are never committed to the repo.
