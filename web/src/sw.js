/* fqr Scan service worker: the app shell and the decoder are cached so that
   the scanner works without a connection. The cache name carries the build
   version; a new build installs next to the old one and takes over when the
   page asks for it (or when all its tabs are closed). */
"use strict";
const VERSION = "__VERSION__";
const CACHE = "fqr-scan-" + VERSION;
const SHELL = __SHELL__;
const DECODER = __DECODER__;      // [files of the SIMD build, files of the fallback build]

function hasSimd() {
  try {
    return WebAssembly.validate(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 5, 1, 96, 0, 1, 123, 3, 2, 1, 0, 10,
      10, 1, 8, 0, 65, 0, 253, 15, 253, 98, 11]));
  } catch (e) {
    return false;
  }
}

self.addEventListener("install", (event) => {
  // The decoder build that this browser will use is cached with the shell. "reload" bypasses the
  // HTTP cache: the host lets files be reused for ten minutes, and an update that is installed
  // within that time would otherwise be filled with the files of the previous build.
  event.waitUntil(caches.open(CACHE).then((cache) =>
    cache.addAll(SHELL.concat(DECODER[hasSimd() ? 0 : 1]).map((u) => new Request(u, { cache: "reload" })))));
});

self.addEventListener("activate", (event) => {
  event.waitUntil((async () => {
    for (const key of await caches.keys()) {
      if (key.startsWith("fqr-scan-") && key !== CACHE) await caches.delete(key);
    }
    await self.clients.claim();
  })());
});

self.addEventListener("message", (event) => {
  if (event.data && event.data.type === "SKIP_WAITING") self.skipWaiting();
});

self.addEventListener("fetch", (event) => {
  const req = event.request;
  if (req.method !== "GET") return;
  const url = new URL(req.url);
  if (url.origin !== self.location.origin || !url.href.startsWith(self.registration.scope)) return;
  event.respondWith((async () => {
    const cache = await caches.open(CACHE);
    const hit = await cache.match(req, { ignoreSearch: true });
    if (hit) return hit;
    try {
      const res = await fetch(req);
      // same-origin files of the app that were not precached (the fallback decoder, for example)
      if (res.ok && res.type === "basic") cache.put(req, res.clone()).catch(() => {});
      return res;
    } catch (err) {
      if (req.mode === "navigate") {
        // offline: ".../en/index.html" is the cached ".../en/"; anything else goes to the start page
        // (a redirect, so that the relative addresses in the page stay right)
        const dir = url.href.replace(/[?#].*$/, "").replace(/index\.html$/, "");
        const page = await cache.match(dir);
        if (page) return page;
        if (await cache.match(self.registration.scope)) return Response.redirect(self.registration.scope, 302);
      }
      throw err;
    }
  })());
});
