// OnAir service worker. After the first visit the app runs offline, like an
// installed app. deploy.sh replaces __BUILD_ID__ with a hash of the built app
// files, so each deploy gets its own cache and the browser sees a changed script.

const BUILD = "__BUILD_ID__";
const CACHE = `onair-web-${BUILD}`;
const PAGE = "/dect2";   // the page's address: / and /dect2.html redirect here, and a cached redirect cannot answer a page load
// the app files by build id (deploy.sh puts it in the page's addresses too): the edge cache keeps one copy per address
const SHELL = [
  PAGE,
  `/dect2.js?v=${BUILD}`,
  `/dect2.wasm?v=${BUILD}`,
  "/manifest.webmanifest",
  "/icons/icon-192.png",
  "/icons/icon-512.png",
];
const SHELL_PATHS = new Set(SHELL.map((u) => u.split("?")[0]));

const ISOLATION = {
  "Cross-Origin-Opener-Policy": "same-origin",
  "Cross-Origin-Embedder-Policy": "require-corp",
  "Cross-Origin-Resource-Policy": "same-origin",
};

// Every response this worker returns, from cache or network, needs the isolation
// headers. Without them the page loses crossOriginIsolated, and with it
// SharedArrayBuffer, when it is served offline.
function isolated(res) {
  const headers = new Headers(res.headers);
  for (const [name, value] of Object.entries(ISOLATION)) {
    headers.set(name, value);
  }
  return new Response(res.body, { status: res.status, statusText: res.statusText, headers });
}

async function networkFirstPage(event) {
  const cache = await caches.open(CACHE);
  try {
    const res = await fetch(event.request);
    // a redirect (the site sends / and /dect2.html to /dect2) goes back as it is: rebuilt with new headers it
    // becomes an error page
    if (res.type === "opaqueredirect" || (res.status >= 300 && res.status < 400)) {
      return res;
    }
    if (res.ok) {
      event.waitUntil(cache.put(PAGE, res.clone()));
    }
    return isolated(res);
  } catch (err) {
    const cached = await cache.match(PAGE);
    if (cached) {
      return isolated(cached);
    }
    throw err;
  }
}

async function cacheFirst(event) {
  const cache = await caches.open(CACHE);
  const hit = await cache.match(event.request, { ignoreSearch: true });   // dect2.js?v=<build>: this cache is that build's already
  if (hit) {
    return isolated(hit);
  }
  return isolated(await fetch(event.request));
}

self.addEventListener("install", (event) => {
  // cache: "reload" skips the browser's HTTP cache, which could still hold the previous build's files
  event.waitUntil(caches.open(CACHE).then((cache) => cache.addAll(SHELL.map((u) => new Request(u, { cache: "reload" })))));
});

self.addEventListener("activate", (event) => {
  event.waitUntil(
    caches.keys()
      .then((names) => Promise.all(
        names
          .filter((name) => name.startsWith("onair-web-") && name !== CACHE)
          .map((name) => caches.delete(name)),
      ))
      .then(() => self.clients.claim()),
  );
});

// The page asks for SKIP_WAITING only when the user clicks "Reload". Nothing
// here forces a reload.
self.addEventListener("message", (event) => {
  if (event.data === "SKIP_WAITING") {
    self.skipWaiting();
  }
});

self.addEventListener("fetch", (event) => {
  const req = event.request;
  const url = new URL(req.url);
  // Cross-origin requests pass through untouched.
  if (req.method !== "GET" || url.origin !== self.location.origin) {
    return;
  }
  if (req.mode === "navigate" || url.pathname === "/" || url.pathname === PAGE || url.pathname === "/dect2.html") {
    event.respondWith(networkFirstPage(event));
    return;
  }
  if (SHELL_PATHS.has(url.pathname)) {
    event.respondWith(cacheFirst(event));
  }
});
