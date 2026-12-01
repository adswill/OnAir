// OnAir web test site. Serves the built files from ASSETS, and the files too big
// for static assets (25 MiB limit) from the BIG R2 bucket. Every response gets the
// cross-origin isolation headers the threaded wasm build needs.

// Names served from R2 first. deploy.sh uploads every file over 25 MiB to R2,
// so any new big file must be listed here too.
const isBig = (key) => key === "dect2.wasm" || key.endsWith(".data");

const ISOLATION_HEADERS = {
  "Cross-Origin-Opener-Policy": "same-origin",
  "Cross-Origin-Embedder-Policy": "require-corp",
  "Cross-Origin-Resource-Policy": "same-origin",
};

const TYPES = {
  ".html": "text/html; charset=utf-8",
  ".js": "text/javascript; charset=utf-8",
  ".wasm": "application/wasm",
  ".webmanifest": "application/manifest+json",
  ".data": "application/octet-stream",
  ".css": "text/css; charset=utf-8",
  ".json": "application/json",
  ".png": "image/png",
  ".svg": "image/svg+xml",
  ".ico": "image/x-icon",
  ".txt": "text/plain; charset=utf-8",
};

function typeFor(path) {
  const dot = path.lastIndexOf(".");
  return dot < 0 ? undefined : TYPES[path.slice(dot).toLowerCase()];
}

// Copies a response and sets the isolation headers plus any extra headers.
function finish(res, extra = {}) {
  const headers = new Headers(res.headers);
  for (const [name, value] of Object.entries({ ...ISOLATION_HEADERS, ...extra })) {
    headers.set(name, value);
  }
  return new Response(res.body, { status: res.status, statusText: res.statusText, headers });
}

function bigResponse(request, obj, key) {
  const headers = new Headers({
    "Content-Type": typeFor(key) ?? "application/octet-stream",
    "Content-Length": String(obj.size),
    "Cache-Control": "no-cache",   // revalidate (a 304 when unchanged): a deploy must reach the next load, not 5 minutes later
    ETag: obj.httpEtag,
  });
  if (request.headers.get("If-None-Match") === obj.httpEtag) {
    obj.body?.cancel();
    return finish(new Response(null, { status: 304, headers }));
  }
  const body = request.method === "HEAD" ? null : obj.body;
  return finish(new Response(body, { headers }));
}

export default {
  async fetch(request, env) {
    if (request.method !== "GET" && request.method !== "HEAD") {
      return finish(new Response("Method not allowed", {
        status: 405,
        headers: { Allow: "GET, HEAD" },
      }));
    }

    const url = new URL(request.url);
    const path = url.pathname === "/" ? "/dect2.html" : url.pathname;
    const key = path.slice(1);
    const isHtml = key.endsWith(".html");

    if (key && isBig(key)) {
      const obj = await env.BIG.get(key);
      if (obj) {
        return bigResponse(request, obj, key);
      }
    }

    const assetUrl = new URL(url);
    assetUrl.pathname = path;
    const res = await env.ASSETS.fetch(new Request(assetUrl, request));

    const extra = {
      // the page, the app and the service worker revalidate on every load, so a deploy is seen at once; icons may wait
      "Cache-Control": key.startsWith("icons/") ? "public, max-age=300" : "no-cache",
    };
    const type = typeFor(key);
    if (type) {
      extra["Content-Type"] = type;
    }
    return finish(res, extra);
  },
};
