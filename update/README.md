# In-app updates

`ezSAMP` checks this folder's `latest.json` on startup (silently, once per
process) and from **Settings → About → Check for updates**.

Feeds, in order:

1. `https://raw.githubusercontent.com/Natarizki/ezSAMP/main/update/latest.json`
2. `https://cdn.jsdelivr.net/gh/Natarizki/ezSAMP@main/update/latest.json`

If a build-time `SAMP_UPDATE_MANIFEST` override is set (see `app/build.gradle`)
it is probed first, which is handy for local testing.

## Publishing an update

1. Bump `versionCode` / `versionName` in `app/build.gradle`.
2. Build and install the APK as usual.
3. Run:

   ```bash
   tools/update/publish_release.sh \
       dist/ezsamp-debug.apk \
       1.0.1-ezsamp \
       10011 \
       "Fixes and improvements" \
       "修复与改进"
   ```

The script:

- verifies the APK version matches `app/build.gradle`,
- creates/updates the GitHub release `v<versionName>` and uploads the APK,
- computes SHA-256 and rewrites `update/latest.json`,
- commits and pushes the manifest.

Installed clients pick it up on the next launch. They verify the SHA-256 of
the downloaded APK before handing it to the Android installer.

## Manifest format

```json
{
  "schema": 1,
  "versionCode": 10011,
  "versionName": "1.0.1-ezsamp",
  "minVersionCode": 0,
  "apkUrl": "https://github.com/Natarizki/ezSAMP/releases/download/v1.0.1-ezsamp/ezsamp-1.0.1-ezsamp.apk",
  "sha256": "<64 hex chars>",
  "sizeBytes": 53000000,
  "releasePageUrl": "https://github.com/Natarizki/ezSAMP/releases",
  "changelogEn": "English notes",
  "changelogZh": "中文更新说明"
}
```

- `apkUrl` + `sha256` enable the in-app downloader. Omit both to only offer a
  "Go to download" button that opens `releasePageUrl`.
- `minVersionCode > 0` makes the update mandatory for older builds.
- URLs must be HTTPS.

`.github/workflows/update-manifest.yml` validates the file on every change.
