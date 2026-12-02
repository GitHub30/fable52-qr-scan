#!/usr/bin/env python3
"""Builds the static site of fqr Scan into web/site/ (Python standard library only).

    python3 web/build.py            # site for https://github30.github.io/fable52-qr-scan/
    SITE_URL=https://example.com/ python3 web/build.py
    OUT_DIR=/tmp/site python3 web/build.py   # another output directory

One page per language is rendered from src/template.html and src/i18n.json
(Japanese at the root, the others in en/, zh/, ko/, vi/), with its own manifest.
The stylesheet and the theme script are inlined and allowed by hash in the
Content-Security-Policy. The service worker gets the list of files to cache and
a version derived from their contents.
"""
import base64, datetime, hashlib, html, json, os, re, shutil, sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "src")
OUT = os.environ.get("OUT_DIR") or os.path.join(HERE, "site")
SITE = os.environ.get("SITE_URL", "https://github30.github.io/fable52-qr-scan/")
if not SITE.endswith("/"):
    SITE += "/"
SITE_PATH = "/" + SITE.split("://", 1)[1].split("/", 1)[1]            # "/fable52-qr-scan/"
REPO = "https://github.com/GitHub30/fable52-qr-scan"
LANGS = ["ja", "en", "zh", "ko", "vi"]
DEFAULT_LANG = "en"                                                    # hreflang x-default
SCREENSHOTS = ["screenshot-narrow.png", "screenshot-wide.png"]         # real screenshots (see tests/screenshots.cjs)
# strings the page script needs at run time
RUNTIME_KEYS = """status_idle status_starting status_scanning status_image status_found
no_code_in_image err_permission err_notfound err_inuse err_insecure err_unsupported err_engine err_image err_generic
kind_url kind_text kind_wifi kind_email kind_tel kind_sms kind_geo kind_contact kind_event wifi_ssid wifi_password
wifi_security copied open_link open_app d_symbol d_ec d_bytes d_frames d_time update_available reload f_inverted f_mirrored
c_name c_org c_tel c_email c_url e_summary e_start e_end e_location m_to m_subject m_body g_lat g_lng""".split()


def read(*parts):
    with open(os.path.join(SRC, *parts), encoding="utf-8") as f:
        return f.read()


def write(rel, text):
    path = os.path.join(OUT, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def esc(s):
    return html.escape(s, quote=True)


def minify_css(css):
    css = re.sub(r"/\*.*?\*/", "", css, flags=re.S)
    css = re.sub(r"\s+", " ", css)
    css = re.sub(r"\s*([{};,>])\s*", r"\1", css)
    return css.replace(";}", "}").strip()


def sha256(text):
    return "sha256-" + base64.b64encode(hashlib.sha256(text.encode("utf-8")).digest()).decode()


def json_for_script(obj):
    """JSON that is safe inside a <script> element."""
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":")).replace("<", "\\u003c").replace("\u2028", "\\u2028") \
        .replace("\u2029", "\\u2029")


def render(template, values, raw):
    def sub(m):
        if m.group(1):
            return raw[m.group(1)]
        return esc(values[m.group(2)])
    return re.sub(r"\{\{\{(\w+)\}\}\}|\{\{(\w+)\}\}", sub, template)


def build_date():
    """Date of the last change of the app (for sitemap lastmod and dateModified), not of the build."""
    if os.environ.get("BUILD_DATE"):
        return os.environ["BUILD_DATE"]
    try:
        import subprocess
        out = subprocess.run(["git", "log", "-1", "--format=%cs", "--", "."], cwd=HERE, capture_output=True, text=True,
                             timeout=20).stdout.strip()
        if re.fullmatch(r"\d{4}-\d\d-\d\d", out):
            return out
    except Exception:
        pass
    return datetime.date.today().isoformat()


def jsonld(L, t, url):
    graph = [
        {"@type": "WebSite", "@id": SITE + "#website", "url": SITE, "name": "fqr Scan",
         "inLanguage": [L[x]["html_lang"] for x in LANGS]},
        {"@type": "WebApplication", "@id": url + "#app", "name": t["app_name"], "alternateName": "fqr Scan", "url": url,
         "description": t["description"], "inLanguage": t["html_lang"], "applicationCategory": "UtilitiesApplication",
         "operatingSystem": "Any", "dateModified": build_date(),
         "browserRequirements": "Requires JavaScript and WebAssembly. A camera is optional: images can be scanned instead.",
         "isAccessibleForFree": True, "offers": {"@type": "Offer", "price": "0", "priceCurrency": "USD"},
         "featureList": [f[0] for f in t["features"]], "image": SITE + "assets/og.png",
         "isPartOf": {"@id": SITE + "#website"}, "sameAs": REPO},
        {"@type": "FAQPage", "@id": url + "#faq", "inLanguage": t["html_lang"],
         "mainEntity": [{"@type": "Question", "name": q, "acceptedAnswer": {"@type": "Answer", "text": a}}
                        for q, a in t["faq"]]},
        {"@type": "HowTo", "@id": url + "#howto", "name": t["how_title"] + ": " + t["h1"], "inLanguage": t["html_lang"],
         "step": [{"@type": "HowToStep", "position": i + 1, "name": n, "text": d} for i, (n, d) in enumerate(t["how"])]},
    ]
    shots = [SITE + "assets/" + f for f in SCREENSHOTS if os.path.exists(os.path.join(SRC, "assets", f))]
    if shots:
        graph[1]["screenshot"] = shots
    return json_for_script({"@context": "https://schema.org", "@graph": graph})


def manifest(t, lang):
    base = "" if not t["path"] else "../"
    return json.dumps({
        "id": SITE_PATH + t["path"],
        "name": t["app_name"],
        "short_name": t["short_name"],
        "description": t["description"],
        "lang": t["html_lang"],
        "dir": "ltr",
        "start_url": "./?source=pwa",
        "scope": base or "./",
        "display": "fullscreen",
        "display_override": ["fullscreen", "standalone", "minimal-ui"],
        "orientation": "any",
        "background_color": "#0b0f15",
        "theme_color": "#0b0f15",
        "categories": ["utilities", "productivity"],
        "prefer_related_applications": False,
        "screenshots": [
            {"src": base + "assets/" + f, "sizes": size, "type": "image/png", "form_factor": form, "label": t["h1"]}
            for f, size, form in (("screenshot-narrow.png", "824x1830", "narrow"), ("screenshot-wide.png", "2560x1600", "wide"))
            if os.path.exists(os.path.join(SRC, "assets", f))],
        "icons": [
            {"src": base + "assets/icon-192.png", "sizes": "192x192", "type": "image/png", "purpose": "any"},
            {"src": base + "assets/icon-512.png", "sizes": "512x512", "type": "image/png", "purpose": "any"},
            {"src": base + "assets/icon-maskable-512.png", "sizes": "512x512", "type": "image/png", "purpose": "maskable"},
        ],
    }, ensure_ascii=False, indent=1) + "\n"


def main():
    L = json.loads(read("i18n.json"))
    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    os.makedirs(OUT)
    for d in ("assets", "js", "wasm", "article"):     # article: images of the write-up about the project
        if os.path.isdir(os.path.join(SRC, d)):
            shutil.copytree(os.path.join(SRC, d), os.path.join(OUT, d))
    os.remove(os.path.join(OUT, "js", "theme.js"))                      # inlined

    template = read("template.html")
    css = minify_css(read("styles.css"))
    theme_js = read("js", "theme.js").strip()
    csp = "; ".join([
        "default-src 'self'",
        "script-src 'self' 'wasm-unsafe-eval' '%s'" % sha256(theme_js),
        "style-src '%s'" % sha256(css),
        "img-src 'self' data: blob:",
        "media-src 'self' blob:",
        "connect-src 'self'",
        "worker-src 'self'",
        "manifest-src 'self'",
        "object-src 'none'",
        "base-uri 'none'",
        "form-action 'none'",
    ])
    url_of = {x: SITE + L[x]["path"] for x in LANGS}
    pages = []
    for lang in LANGS:
        t = L[lang]
        base = "../" if t["path"] else "./"
        hreflang = "\n".join(
            ['<link rel="alternate" hreflang="%s" href="%s">' % (L[x]["html_lang"], url_of[x]) for x in LANGS] +
            ['<link rel="alternate" hreflang="x-default" href="%s">' % url_of[DEFAULT_LANG]])
        raw = {
            "csp": esc(csp),
            "hreflang": hreflang,
            "og_alternates": "\n".join('<meta property="og:locale:alternate" content="%s">' % L[x]["og_locale"]
                                       for x in LANGS if x != lang),
            "jsonld": jsonld(L, t, url_of[lang]),
            "css": css,
            "theme_js": theme_js,
            "lang_menu": "".join('<li><a href="%s%s" hreflang="%s" lang="%s"%s>%s</a></li>' % (
                base, L[x]["path"], L[x]["html_lang"], L[x]["html_lang"], ' aria-current="page"' if x == lang else "",
                esc(L[x]["lang_name"])) for x in LANGS),
            "lang_links": "".join('<li><a href="%s%s" hreflang="%s" lang="%s"%s>%s</a></li>' % (
                base, L[x]["path"], L[x]["html_lang"], L[x]["html_lang"], ' aria-current="page"' if x == lang else "",
                esc(L[x]["lang_name"])) for x in LANGS),
            "features_html": "".join("<li><h3>%s</h3><p>%s</p></li>" % (esc(a), esc(b)) for a, b in t["features"]),
            "how_html": "".join("<li><h3>%s</h3><p>%s</p></li>" % (esc(a), esc(b)) for a, b in t["how"]),
            "faq_html": "".join("<div><h3>%s</h3><p>%s</p></div>" % (esc(q), esc(a)) for q, a in t["faq"]),
            "runtime_json": json_for_script({k: t[k] for k in RUNTIME_KEYS}),
        }
        values = dict({k: v for k, v in t.items() if isinstance(v, str)}, base=base, site=SITE, url=url_of[lang])
        rel = t["path"] + "index.html"
        write(rel, render(template, values, raw))
        write(t["path"] + "manifest.webmanifest", manifest(t, lang))
        pages.append(t["path"])

    # 404 page of GitHub Pages: a way back, in every language
    links = "".join('<li lang="%s">%s: <a href="%s%s">%s</a></li>' % (
        L[x]["html_lang"], esc(L[x]["page_404"]), SITE_PATH, L[x]["path"], esc(L[x]["short_name"] + " (" + L[x]["lang_name"] + ")"))
        for x in LANGS)
    write("404.html", "<!doctype html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">"
          "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\"><meta name=\"robots\" content=\"noindex\">"
          "<meta name=\"color-scheme\" content=\"light dark\">"
          "<title>%s | fqr Scan</title><style>body{font:16px/1.6 system-ui,sans-serif;margin:10vh auto;max-width:32em;"
          "padding:0 16px}a{display:inline-block;padding:12px 4px}</style></head><body>"
          "<h1>404</h1><ul>%s</ul></body></html>\n" % (esc(L["en"]["page_404"]), links))

    today = build_date()
    alt = "".join('    <xhtml:link rel="alternate" hreflang="%s" href="%s"/>\n' % (L[x]["html_lang"], url_of[x]) for x in LANGS) + \
          '    <xhtml:link rel="alternate" hreflang="x-default" href="%s"/>\n' % url_of[DEFAULT_LANG]
    write("sitemap.xml", '<?xml version="1.0" encoding="UTF-8"?>\n'
          '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9" xmlns:xhtml="http://www.w3.org/1999/xhtml">\n' +
          "".join("  <url>\n    <loc>%s</loc>\n    <lastmod>%s</lastmod>\n%s  </url>\n" % (url_of[x], today, alt) for x in LANGS) +
          "</urlset>\n")
    bots = ["GPTBot", "OAI-SearchBot", "ChatGPT-User", "ClaudeBot", "Claude-User", "Claude-SearchBot", "PerplexityBot",
            "Perplexity-User", "Google-Extended", "Applebot-Extended", "CCBot", "Bingbot"]
    write("robots.txt", "User-agent: *\nAllow: /\n\n" + "".join("User-agent: %s\nAllow: /\n\n" % b for b in bots) +
          "Sitemap: %ssitemap.xml\n" % SITE)
    for name in ("llms.txt", "llms-full.txt"):
        write(name, read(name).replace("{{site}}", SITE).replace("{{repo}}", REPO))
    write(".nojekyll", "")

    # service worker: files of the app shell and a version from their contents
    shell = ["./"] + [p for p in pages if p] + [p + "manifest.webmanifest" for p in pages] + [
        "js/app.js", "js/payload.js", "js/worker.js", "assets/icon.svg", "assets/icon-192.png", "assets/icon-512.png",
        "assets/icon-maskable-512.png", "assets/apple-touch-icon.png"]
    decoder = [["wasm/fqr-simd.js", "wasm/fqr-simd.wasm"], ["wasm/fqr.js", "wasm/fqr.wasm"]]
    h = hashlib.sha256()
    for rel in sorted(shell + decoder[0] + decoder[1]):
        path = os.path.join(OUT, rel if not rel.endswith("/") else rel + "index.html")
        with open(os.path.normpath(path), "rb") as f:
            h.update(rel.encode() + b"\0" + f.read())
    sw = read("sw.js")
    h.update(sw.encode())
    write("sw.js", sw.replace("__VERSION__", h.hexdigest()[:12]).replace("__SHELL__", json.dumps(shell))
          .replace("__DECODER__", json.dumps(decoder)))

    total = sum(os.path.getsize(os.path.join(dp, f)) for dp, _, fs in os.walk(OUT) for f in fs)
    print("site built in %s: %d files, %.0f KB, version %s" % (
        os.path.relpath(OUT), sum(len(fs) for _, _, fs in os.walk(OUT)), total / 1024, h.hexdigest()[:12]))


if __name__ == "__main__":
    sys.exit(main())
