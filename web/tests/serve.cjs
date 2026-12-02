// Static file server for local tests: serves web/site under /fable52-qr-scan/ like GitHub Pages
// (gzip, short cache lifetime).   node web/tests/serve.cjs [port]
const http = require("http"), fs = require("fs"), path = require("path"), zlib = require("zlib");
const ROOT = path.resolve(process.env.SITE_DIR || path.join(__dirname, "..", "site")), PREFIX = "/fable52-qr-scan/", PORT = Number(process.argv[2] || 8766);
const TYPES = { ".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8", ".css": "text/css; charset=utf-8",
  ".json": "application/json", ".webmanifest": "application/manifest+json", ".wasm": "application/wasm", ".png": "image/png",
  ".svg": "image/svg+xml", ".txt": "text/plain; charset=utf-8", ".xml": "application/xml" };
http.createServer((req, res) => {
  let p = decodeURIComponent(req.url.split("?")[0]);
  if (p === "/robots.txt") { res.writeHead(404); res.end(); return; }      // as on github.io: nothing at the host root
  if (!p.startsWith(PREFIX)) { res.writeHead(404, { "content-type": "text/html" }); res.end("not found"); return; }
  let file = path.normalize(path.join(ROOT, p.slice(PREFIX.length)));
  if (!file.startsWith(ROOT)) { res.writeHead(403); res.end(); return; }
  if (fs.existsSync(file) && fs.statSync(file).isDirectory()) file = path.join(file, "index.html");
  if (!fs.existsSync(file)) { res.writeHead(404, { "content-type": "text/html; charset=utf-8" }); res.end(fs.readFileSync(path.join(ROOT, "404.html"))); return; }
  const body = fs.readFileSync(file), type = TYPES[path.extname(file)] || "application/octet-stream";
  const head = { "content-type": type, "cache-control": "max-age=600", "vary": "Accept-Encoding" };
  if (/gzip/.test(req.headers["accept-encoding"] || "") && !/png$/.test(type)) {
    head["content-encoding"] = "gzip";
    res.writeHead(200, head); res.end(zlib.gzipSync(body));
  } else { res.writeHead(200, head); res.end(body); }
}).listen(PORT, "127.0.0.1", () => console.log("serving " + ROOT + " at http://127.0.0.1:" + PORT + PREFIX));
