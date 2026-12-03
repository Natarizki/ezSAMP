#!/usr/bin/env python3
"""Publish the ezSAMP game-data distribution and Worker using the Cloudflare
REST API directly.

Wrangler cannot run on Termux/Android: it bundles `workerd`, which has no
Android arm64 build ("Unsupported platform: android arm64 LE"). This script
needs only Python's standard library, so it works on the phone that builds the
APK, and on any PC as well.

Usage
-----
    export CLOUDFLARE_API_TOKEN=...          # required
    export CLOUDFLARE_ACCOUNT_ID=...         # optional if the token sees one account
    tools/cloudflare/deploy.py --dist build/distribution

    # Re-run only the Worker after a permission/config fix:
    tools/cloudflare/deploy.py --skip-upload

API token permissions (Account scope):
    Workers Scripts        Edit
    Workers R2 Storage     Edit
    Account Settings       Read   (only needed to read the workers.dev subdomain)

What it does
------------
1. resolves the account and finds/creates the R2 bucket
2. uploads worker.js and binds the bucket as GAMEDATA (cheap, so permission
   problems surface before the 2.1 GB upload)
3. enables the script on workers.dev
4. uploads chunks, then manifest.json last
5. fetches the manifest and a byte range of the first chunk to prove the whole
   path works

The resulting URL is printed and saved to build/cloudflare-manifest-url.txt.
"""

import argparse
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from concurrent.futures import ThreadPoolExecutor, as_completed
from threading import Lock

API = "https://api.cloudflare.com/client/v4"
HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_DIST = os.path.join("build", "distribution")
DEFAULT_BUCKET = "ezsamp-gamedata"
DEFAULT_SCRIPT = "ezsamp-gamedata"


# --------------------------------------------------------------------------
# HTTP helpers


class ApiError(RuntimeError):
    def __init__(self, status, detail, url=""):
        self.status = status
        self.detail = detail
        self.url = url
        super().__init__("HTTP %s: %s" % (status, detail))


def _api_request(token, method, path, body=None, timeout=90):
    data = json.dumps(body).encode("utf-8") if body is not None else None
    headers = {
        "Authorization": "Bearer " + token,
        "Accept": "application/json",
    }
    if data is not None:
        headers["Content-Type"] = "application/json"
    url = API + path
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            status = resp.status
            raw = resp.read()
    except urllib.error.HTTPError as e:
        status = e.code
        raw = e.read()
    except Exception as e:  # network failures are not API errors
        raise ApiError(0, str(e), url)

    try:
        payload = json.loads(raw.decode("utf-8", "replace")) if raw else {}
    except ValueError:
        payload = {}

    if status != 200 or not payload.get("success", False):
        errors = payload.get("errors") or []
        detail = "; ".join(
            "%s%s" % (e.get("code", ""), (": " + e["message"]) if e.get("message") else "")
            for e in errors
        )
        if not detail:
            detail = raw.decode("utf-8", "replace")[:400] or "empty response"
        raise ApiError(status, detail, url)
    return payload.get("result")


def api(token, method, path, body=None, timeout=90):
    return _api_request(token, method, path, body=body, timeout=timeout)


def resolve_account(token, explicit):
    if explicit:
        return explicit
    accounts = api(token, "GET", "/accounts?per_page=50")
    if not accounts:
        raise SystemExit(
            "error: this token cannot see any account; set CLOUDFLARE_ACCOUNT_ID"
        )
    if len(accounts) > 1:
        print("This token can see several accounts:", file=sys.stderr)
        for a in accounts:
            print("  %s  %s" % (a.get("id"), a.get("name", "")), file=sys.stderr)
        raise SystemExit("error: set CLOUDFLARE_ACCOUNT_ID to the one you want")
    return accounts[0]["id"]


# --------------------------------------------------------------------------
# R2


def ensure_bucket(token, account, bucket):
    result = api(token, "GET", "/accounts/%s/r2/buckets?per_page=1000" % account)
    buckets = result if isinstance(result, list) else (result or {}).get("buckets", [])
    names = {b.get("name") for b in buckets}
    if bucket in names:
        print("bucket   : %s (exists)" % bucket)
        return
    try:
        api(token, "POST", "/accounts/%s/r2/buckets" % account, {"name": bucket})
        print("bucket   : %s (created)" % bucket)
    except ApiError as e:
        if "already exists" in e.detail.lower():
            print("bucket   : %s (exists)" % bucket)
            return
        if e.status == 403 or "enable r2" in e.detail.lower():
            raise SystemExit(
                "error: cannot create R2 bucket %r: %s\n"
                "hint: open the Cloudflare dashboard -> R2 and click Enable R2 "
                "(accept the terms). The free tier covers this pack." % (bucket, e.detail)
            )
        raise


class UploadProgress:
    def __init__(self, total_bytes, total_files):
        self.total_bytes = total_bytes
        self.total_files = total_files
        self.done_bytes = 0
        self.done_files = 0
        self.started = time.time()
        self.lock = Lock()

    def add(self, size):
        with self.lock:
            self.done_bytes += size
            self.done_files += 1
            elapsed = max(0.001, time.time() - self.started)
            speed = self.done_bytes / elapsed
            left = max(0, self.total_bytes - self.done_bytes)
            eta = left / speed if speed else 0
            print(
                "[%2d/%2d] %6.0f/%6.0f MiB  %6.1f MiB/s  ETA %s"
                % (
                    self.done_files,
                    self.total_files,
                    self.done_bytes / 2**20,
                    self.total_bytes / 2**20,
                    speed / 2**20,
                    _duration(eta),
                ),
                flush=True,
            )


def _duration(seconds):
    seconds = int(max(0, seconds))
    if seconds >= 3600:
        return "%d:%02d:%02d" % (seconds // 3600, (seconds % 3600) // 60, seconds % 60)
    return "%02d:%02d" % (seconds // 60, seconds % 60)


def upload_object(token, account, bucket, key, path, attempts=4, timeout=3600):
    """PUT one object. The API takes the raw body (max 300 MB per call)."""
    size = os.path.getsize(path)
    url = "%s/accounts/%s/r2/buckets/%s/objects/%s" % (
        API,
        account,
        bucket,
        urllib.parse.quote(key, safe="/-._~"),
    )

    last = None
    for attempt in range(1, attempts + 1):
        headers = {
            "Authorization": "Bearer " + token,
            "Content-Type": "application/octet-stream",
            "Content-Length": str(size),
            "Accept": "application/json",
        }
        try:
            with open(path, "rb") as fh:
                req = urllib.request.Request(url, data=fh, headers=headers, method="PUT")
                with urllib.request.urlopen(req, timeout=timeout) as resp:
                    raw = resp.read()
            payload = json.loads(raw.decode("utf-8", "replace"))
            if not payload.get("success", False):
                raise ApiError(200, json.dumps(payload.get("errors")), url)
            got = int(payload["result"]["size"])
            if got != size:
                raise ApiError(200, "stored %d of %d bytes" % (got, size), url)
            return
        except urllib.error.HTTPError as e:
            body = e.read().decode("utf-8", "replace")[:300]
            last = ApiError(e.code, body, url)
            if e.code in (400, 401, 403, 404, 413) or attempt == attempts:
                raise last
        except (urllib.error.URLError, TimeoutError, ConnectionError, OSError) as e:
            last = ApiError(0, str(e), url)
            if attempt == attempts:
                raise last
        if attempt < attempts:
            delay = min(20, 2**attempt)
            print(
                "  retry %d/%d for %s in %ds (%s)"
                % (attempt, attempts, key, delay, last.detail),
                file=sys.stderr,
            )
            time.sleep(delay)


# --------------------------------------------------------------------------
# Worker


def deploy_worker(token, account, script_name, bucket, subdomain):
    worker_path = os.path.join(HERE, "worker.js")
    with open(worker_path, "rb") as f:
        worker = f.read()

    metadata = {
        "main_module": "worker.js",
        "compatibility_date": "2025-06-01",
        "bindings": [
            {"type": "r2_bucket", "name": "GAMEDATA", "bucket_name": bucket}
        ],
    }

    boundary = "----ezsamp" + os.urandom(8).hex()
    b = boundary.encode()
    body = b"".join(
        [
            b"--" + b + b"\r\n",
            b'Content-Disposition: form-data; name="metadata"\r\n',
            b"Content-Type: application/json\r\n\r\n",
            json.dumps(metadata).encode(),
            b"\r\n",
            b"--" + b + b"\r\n",
            b'Content-Disposition: form-data; name="worker.js"; filename="worker.js"\r\n',
            b"Content-Type: application/javascript+module\r\n\r\n",
            worker,
            b"\r\n",
            b"--" + b + b"--\r\n",
        ]
    )

    url = "%s/accounts/%s/workers/scripts/%s" % (API, account, script_name)
    req = urllib.request.Request(
        url,
        data=body,
        method="PUT",
        headers={
            "Authorization": "Bearer " + token,
            "Content-Type": "multipart/form-data; boundary=" + boundary,
            "Accept": "application/json",
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=120) as resp:
            raw = resp.read()
    except urllib.error.HTTPError as e:
        raise ApiError(e.code, e.read().decode("utf-8", "replace")[:500], url)
    payload = json.loads(raw.decode("utf-8", "replace"))
    if not payload.get("success", False):
        raise ApiError(200, json.dumps(payload.get("errors")), url)
    print("worker   : %s (uploaded)" % script_name)

    # Enabling the route is idempotent; a failure here is not fatal because the
    # dashboard may already have it enabled.
    try:
        api(
            token,
            "POST",
            "/accounts/%s/workers/scripts/%s/subdomain" % (account, script_name),
            {"enabled": True, "previews_enabled": False},
        )
        print("workers.dev: enabled")
    except ApiError as e:
        print("warning: could not enable workers.dev route: %s" % e.detail, file=sys.stderr)
    return subdomain


def get_subdomain(token, account, explicit):
    if explicit:
        return explicit
    try:
        result = api(token, "GET", "/accounts/%s/workers/subdomain" % account)
        sub = (result or {}).get("subdomain", "")
    except ApiError as e:
        sub = ""
        print("warning: could not read workers.dev subdomain: %s" % e.detail, file=sys.stderr)
    if not sub:
        raise SystemExit(
            "error: no workers.dev subdomain on this account.\n"
            "Open Cloudflare dashboard -> Workers & Pages, pick/register a\n"
            "workers.dev subdomain, then re-run with --subdomain <name>."
        )
    return sub


# --------------------------------------------------------------------------
# Verification


def fetch(url, headers=None, timeout=30):
    req = urllib.request.Request(url, headers=headers or {})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.status, resp.read(), dict(resp.headers)
    except urllib.error.HTTPError as e:
        return e.code, e.read(), dict(e.headers)


def verify(manifest_url):
    last = ""
    for attempt in range(1, 9):
        try:
            status, raw, _ = fetch(manifest_url)
            if status == 200:
                manifest = json.loads(raw.decode("utf-8"))
                if manifest.get("schema") != 1:
                    raise SystemExit("error: manifest schema is not 1")
                pkg = manifest.get("game", {}).get("packages", [{}])[0]
                first = pkg.get("chunks", [{}])[0]
                chunk_url = urllib.parse.urljoin(manifest_url, first.get("url", ""))
                st, body, hdrs = fetch(
                    chunk_url, headers={"Range": "bytes=0-15"}, timeout=30
                )
                print("verify   : manifest 200 (version %s, %d chunks)"
                      % (manifest.get("version"), len(pkg.get("chunks", []))))
                if st not in (200, 206):
                    raise SystemExit(
                        "error: first chunk returned HTTP %s (expected 200/206)" % st
                    )
                print("verify   : first chunk %s, %d bytes via %s"
                      % (st, len(body), "range" if st == 206 else "full body"))
                return manifest_url
            last = "HTTP %s" % status
        except (urllib.error.URLError, TimeoutError, ConnectionError, OSError) as e:
            last = str(e)
        except ValueError:
            last = "manifest is not JSON yet"
        print("verify   : attempt %d/8 not ready (%s)" % (attempt, last))
        time.sleep(5)
    raise SystemExit("error: could not verify %s: %s" % (manifest_url, last))


# --------------------------------------------------------------------------


def main():
    ap = argparse.ArgumentParser(
        description="Deploy the ezSAMP game-data Worker and chunks via the Cloudflare API.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__.split("What it does")[0],
    )
    ap.add_argument("--dist", default=DEFAULT_DIST, help="output of build_distribution.py")
    ap.add_argument("--bucket", default=DEFAULT_BUCKET)
    ap.add_argument("--script", default=DEFAULT_SCRIPT)
    ap.add_argument("--subdomain", default=os.environ.get("CLOUDFLARE_WORKERS_SUBDOMAIN", ""))
    ap.add_argument("--concurrency", type=int, default=3, help="parallel chunk uploads")
    ap.add_argument("--skip-upload", action="store_true", help="only deploy the Worker")
    ap.add_argument("--skip-worker", action="store_true", help="only upload data")
    args = ap.parse_args()

    token = os.environ.get("CLOUDFLARE_API_TOKEN", "").strip()
    if not token:
        raise SystemExit(
            "error: set CLOUDFLARE_API_TOKEN (dashboard -> My Profile -> API Tokens)"
        )
    if args.concurrency < 1 or args.concurrency > 8:
        raise SystemExit("error: --concurrency must be 1..8")

    dist = os.path.abspath(args.dist)
    manifest_path = os.path.join(dist, "manifest.json")
    chunks_dir = os.path.join(dist, "chunks")
    if not args.skip_upload:
        if not os.path.isfile(manifest_path):
            raise SystemExit("error: missing %s (run build_distribution.py first)" % manifest_path)
        if not os.path.isdir(chunks_dir):
            raise SystemExit("error: missing %s" % chunks_dir)

    account = resolve_account(token, os.environ.get("CLOUDFLARE_ACCOUNT_ID", "").strip())
    print("account  : %s" % account)

    ensure_bucket(token, account, args.bucket)

    if not args.skip_worker:
        subdomain = get_subdomain(token, account, args.subdomain)
        deploy_worker(token, account, args.script, args.bucket, subdomain)
    else:
        subdomain = get_subdomain(token, account, args.subdomain)

    manifest_url = "https://%s.%s.workers.dev/gamedata/manifest.json" % (
        args.script,
        subdomain,
    )
    print("feed     : %s" % manifest_url)

    if not args.skip_upload:
        chunks = []
        for root, _, files in os.walk(chunks_dir):
            for name in sorted(files):
                path = os.path.join(root, name)
                rel = os.path.relpath(path, dist).replace(os.sep, "/")
                chunks.append((path, "gamedata/" + rel))
        chunks.sort(key=lambda item: item[1])

        total = sum(os.path.getsize(p) for p, _ in chunks) + os.path.getsize(manifest_path)
        print(
            "upload   : %d chunks + manifest, %.1f MiB, %d parallel"
            % (len(chunks), total / 2**20, args.concurrency)
        )
        progress = UploadProgress(total, len(chunks) + 1)

        with ThreadPoolExecutor(max_workers=args.concurrency) as pool:
            futures = {
                pool.submit(
                    upload_object, token, account, args.bucket, key, path
                ): (path, key)
                for path, key in chunks
            }
            try:
                for fut in as_completed(futures):
                    fut.result()
                    progress.add(os.path.getsize(futures[fut][0]))
            except KeyboardInterrupt:
                pool.shutdown(wait=False, cancel_futures=True)
                raise SystemExit("cancelled")

        # Manifest last: a client can never see a manifest that points at a
        # chunk which has not landed yet.
        upload_object(
            token, account, args.bucket, "gamedata/manifest.json", manifest_path
        )
        progress.add(os.path.getsize(manifest_path))

    verify(manifest_url)

    out_dir = os.path.join("build")
    os.makedirs(out_dir, exist_ok=True)
    with open(os.path.join(out_dir, "cloudflare-manifest-url.txt"), "w") as f:
        f.write(manifest_url + "\n")

    print()
    print("Next: build the APK with this feed baked in:")
    print("  export SAMP_GAMEDATA_MANIFEST='%s'" % manifest_url)
    print("  tools/termux/package.sh dist/native-final dist/ezsamp-debug.apk")
    print()
    print("URL saved to build/cloudflare-manifest-url.txt")


if __name__ == "__main__":
    try:
        main()
    except ApiError as e:
        print("error: %s" % e, file=sys.stderr)
        if e.status in (401, 403):
            print(
                "hint: the token needs Workers Scripts:Edit and Workers R2 Storage:Edit\n"
                "      (plus Account Settings:Read for the workers.dev subdomain).",
                file=sys.stderr,
            )
        sys.exit(1)
