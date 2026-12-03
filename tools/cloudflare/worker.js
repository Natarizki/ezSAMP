// Cloudflare Worker: serve the ezSAMP game-data distribution from R2.
//
// URL and R2 key layout are identical (only the leading slash is dropped):
//   https://<worker>/gamedata/manifest.json
//     -> R2 key gamedata/manifest.json
//   https://<worker>/gamedata/chunks/<package>/0000
//     -> R2 key gamedata/chunks/<package>/0000
//
// Supports HTTP Range so the Android client can resume a chunk mid-download.

const PREFIX = "/gamedata/";

function contentType(key) {
  if (key.endsWith(".json")) return "application/json; charset=utf-8";
  return "application/octet-stream";
}

function baseHeaders(obj, key) {
  const headers = new Headers();
  obj.writeHttpMetadata(headers);
  headers.set("etag", obj.httpEtag);
  headers.set("accept-ranges", "bytes");
  headers.set("content-type", contentType(key));
  headers.set("access-control-allow-origin", "*");
  headers.set(
    "cache-control",
    key.endsWith("manifest.json")
      ? "no-cache"
      : "public, max-age=31536000, immutable",
  );
  return headers;
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (!url.pathname.startsWith(PREFIX)) {
      return new Response("Not found", { status: 404 });
    }

    let key;
    try {
      // Keep the "gamedata/" prefix: keys in R2 are stored under it.
      key = decodeURIComponent(url.pathname.slice(1));
    } catch {
      return new Response("Bad request", { status: 400 });
    }
    if (!key || key === "gamedata" || key.includes("..") || key.includes("//")) {
      return new Response("Bad request", { status: 400 });
    }

    if (request.method !== "GET" && request.method !== "HEAD") {
      return new Response("Method not allowed", {
        status: 405,
        headers: { allow: "GET, HEAD" },
      });
    }

    const obj = await env.GAMEDATA.get(key);
    if (!obj) {
      return new Response("Not found", { status: 404 });
    }

    const headers = baseHeaders(obj, key);

    // HEAD: metadata only.
    if (request.method === "HEAD") {
      headers.set("content-length", String(obj.size));
      return new Response(null, { status: 200, headers });
    }

    // Range request (resume a partially downloaded chunk).
    const range = request.headers.get("range");
    if (range) {
      const match = /^bytes=(\d*)-(\d*)$/.exec(range.trim());
      if (match && obj.size > 0) {
        let start;
        let end;
        if (match[1] === "") {
          // Suffix range: bytes=-N
          const suffix = match[2] === "" ? 0 : Number(match[2]);
          start = Math.max(0, obj.size - suffix);
          end = obj.size - 1;
        } else {
          start = Number(match[1]);
          end = match[2] === "" ? obj.size - 1 : Number(match[2]);
          if (end >= obj.size) end = obj.size - 1;
        }

        if (start > end || start >= obj.size) {
          return new Response(null, {
            status: 416,
            headers: { "content-range": `bytes */${obj.size}` },
          });
        }

        const length = end - start + 1;
        const part = await env.GAMEDATA.get(key, {
          range: { offset: start, length },
        });
        if (!part) {
          return new Response(null, {
            status: 416,
            headers: { "content-range": `bytes */${obj.size}` },
          });
        }

        headers.set("content-range", `bytes ${start}-${end}/${obj.size}`);
        headers.set("content-length", String(length));
        return new Response(part.body, { status: 206, headers });
      }
    }

    headers.set("content-length", String(obj.size));
    return new Response(obj.body, { status: 200, headers });
  },
};
