# Self-hosted game-data download (Cloudflare Workers + R2)

The launcher can download the game-data pack instead of requiring a manual ZIP
import. The client already implements the protocol (`GamedataInstallerTask` +
`ChunkDownloader`); this folder provides the server side.

> **Copyright:** the pack contains Rockstar game data. Keep the bucket private
> and only serve it to your own users. Do not publish it as a public mirror.

## Why R2

- Workers alone have no persistent storage and static assets are limited to
  25 MiB per file; the lite pack is ~2.1 GB.
- R2 free tier: 10 GB storage, 1M writes/month, 10M reads/month, **zero egress
  fees**. One user pulls ~34 chunks + 1 manifest, so thousands of installs fit
  comfortably.
- The Worker streams R2 objects (no buffering of the 2 GB pack in memory) and
  forwards HTTP `Range` so the Android client can resume an interrupted chunk.

## One-time setup

1. In the Cloudflare dashboard open **R2** and click **Enable R2** (the free
   tier covers this pack).
2. Create an API token: **My Profile → API Tokens → Create Token → Custom
   token**, with these account permissions:

   | Permission | Access |
   | --- | --- |
   | Workers Scripts | Edit |
   | Workers R2 Storage | Edit |
   | Account Settings | Read |

   Account-scoped is enough; no zone permissions are needed.
3. Export the token and account ID (the ID is in the dashboard URL, or under
   **Workers & Pages** → account overview):

   ```bash
   export CLOUDFLARE_API_TOKEN=...
   export CLOUDFLARE_ACCOUNT_ID=...
   ```

4. Make sure the account has a `workers.dev` subdomain
   (**Workers & Pages** → overview). If it is missing, register one there.

### Wrangler on Android

`wrangler` **cannot run on Termux**: it bundles `workerd`, which has no Android
arm64 build and fails with `Unsupported platform: android arm64 LE`. Use
`deploy.py` (below) on the phone. `upload.sh` + `npx wrangler deploy` still work
on a PC.

## Publish the data

1. Build the chunked distribution (default 64 MiB chunks). **Compress the ZIP
   first** — `build_gamedata.py` stores entries uncompressed by default, which
   makes the lite pack 2.1 GB instead of 767 MiB:

   ```bash
   python3 tools/gamedata/recompress_zip.py \
       --zip build/gamedata/gamedata-lite.zip \
       --out build/gamedata/gamedata-lite-deflate.zip

   python3 tools/gamedata/build_distribution.py \
       --zip build/gamedata/gamedata-lite-deflate.zip \
       --out build/distribution
   ```

   (If you rebuild from source, pass `--compress` to `build_gamedata.py` and
   skip the recompress step.) Deflate is verified against every entry CRC and
   the installer's `ZipInputStream` reads it normally; only extraction is
   slightly slower, while the download drops from 2.1 GB to 767 MiB.

   It writes:

   ```
   build/distribution/
     manifest.json
     chunks/gamedata-lite/0000
     chunks/gamedata-lite/0001
     ...
   ```

   `version` is derived from the zip SHA-256, so rebuilt identical packs do not
   trigger a re-download, and any change does.

2. Deploy everything with the REST API (works on Termux):

   ```bash
   tools/cloudflare/deploy.py --dist build/distribution
   ```

   It creates the `ezsamp-gamedata` bucket if needed, uploads the Worker and the
   `GAMEDATA` R2 binding **first** (so token-permission errors fail before the
   2.1 GB upload), then uploads chunks and `manifest.json` last. Finally it
   fetches the manifest and a byte range of the first chunk to verify the whole
   path end to end.

   Useful variants:

   ```bash
   tools/cloudflare/deploy.py --skip-upload   # only (re)deploy the Worker
   tools/cloudflare/deploy.py --skip-worker   # only upload data
   tools/cloudflare/deploy.py --concurrency 4
   ```

   The resulting feed is printed and saved to
   `build/cloudflare-manifest-url.txt`:

   ```
   https://ezsamp-gamedata.<your-subdomain>.workers.dev/gamedata/manifest.json
   ```

3. Build ezSAMP with the feed baked in:

   ```bash
   export SAMP_GAMEDATA_MANIFEST="$(cat build/cloudflare-manifest-url.txt)"
   tools/termux/package.sh dist/native-final dist/ezsamp-debug.apk
   ```

   `app/build.gradle` picks up `SAMP_GAMEDATA_MANIFEST` from the environment or
   `local.properties`, and `BuildConfig.GAMEDATA_MANIFEST_URL` overrides the
   empty `gamedata_manifest_url` resource. Without it, the button keeps showing
   "No download source configured".

### Manual bucket / upload (PC)

If you are on a PC and prefer wrangler:

```bash
cd tools/cloudflare
npx wrangler login
npx wrangler r2 bucket create ezsamp-gamedata   # skip if deploy.py made it
./upload.sh ../../build/distribution ezsamp-gamedata
npx wrangler deploy
```

`wrangler.toml` binds the bucket as `GAMEDATA`.

## Updating the data later

Rebuild the zip (ideally with `--compress`, or re-run `recompress_zip.py`), then
re-run `build_distribution.py` and `deploy.py`. The manifest version is
content-derived, so installed clients will see the new pack automatically.
Rebuild the app only if the version in `app/build.gradle` changed.

## Notes

- URL and R2 keys are identical: `gamedata/manifest.json` and
  `gamedata/chunks/<package>/<0000>` (the Worker keeps the `gamedata/` prefix
  when reading from R2).
- `manifest.json` is served `no-cache`; chunks are `immutable` for a year.
- The bucket stays private; only the Worker binding can read it.
- `deploy.py` refuses to continue on a 401/403 and prints the permissions the
  token is missing.
- To test locally: `npx wrangler dev` (on a PC) and point
  `SAMP_GAMEDATA_MANIFEST` at `http://127.0.0.1:8787/gamedata/manifest.json` in
  a debug build.
