// End-to-end test of fqr Scan in Chromium with a fake camera (Playwright).
//   python3 web/build.py && python3 web/tests/make_fixtures.py /tmp/fqr-fixtures
//   (serve web/site under /fable52-qr-scan/ on port 8765, see web/README.md)
//   node web/tests/e2e.cjs
const { chromium } = require("playwright");

const BASE = process.env.BASE_URL || "http://127.0.0.1:8765/fable52-qr-scan/";
const FIX = process.env.FIXTURES || "/tmp/fqr-fixtures";
const SHOTS = process.env.SHOTS || "";
const CAMERA_TEXT = "https://example.com/fqr-scan-e2e?camera=1";
let failed = 0;
const problems = [];

function check(name, cond, detail) {
  console.log((cond ? "ok   " : "FAIL ") + name + (detail !== undefined && !cond ? "  -> " + detail : ""));
  if (!cond) failed++;
}

function watch(page, label) {
  page.on("console", (m) => { if (m.type() === "error") problems.push(label + " console: " + m.text()); });
  page.on("pageerror", (e) => problems.push(label + " pageerror: " + e.message));
  page.on("dialog", (d) => { problems.push(label + " unexpected JS dialog: " + d.message()); d.dismiss().catch(() => {}); });
  page.on("requestfailed", (r) => problems.push(label + " request failed: " + r.url()));
}

async function withBrowser(video, fakeUi, fn) {
  const args = ["--use-fake-device-for-media-stream"];
  if (fakeUi) args.push("--use-fake-ui-for-media-stream");
  if (video) args.push("--use-file-for-fake-video-capture=" + FIX + "/" + video);
  // E2E_PROXY: proxy for a remote BASE_URL (for example the deployed site from a sandbox)
  const browser = await chromium.launch({ args, proxy: process.env.E2E_PROXY ? { server: process.env.E2E_PROXY } : undefined });
  try { await fn(browser); } finally { await browser.close(); }
}

const text = (page, sel) => page.locator(sel).innerText();
const open = (page, sel, timeout) => page.locator(sel + "[open]").waitFor({ timeout: timeout || 20000 });
// (viewport only: full-page capture hangs in headless Chromium when a fake capture file is configured)
const shot = (page, name) => (SHOTS ? page.screenshot({ path: SHOTS + "/" + name + ".png", timeout: 10000 }).catch(() => {}) : null);

(async () => {
  // ---- camera with a QR code in view
  await withBrowser("camera.y4m", true, async (browser) => {
    const ctx = await browser.newContext({ viewport: { width: 412, height: 915 }, locale: "ja-JP",
      permissions: ["camera", "clipboard-read", "clipboard-write"] });
    const page = await ctx.newPage();
    watch(page, "camera");
    await page.goto(BASE);
    // the click comes right after the load event, while the service worker is still installing:
    // a first visit must not be reloaded under the person's hands
    await page.click("#btn-start");
    check("japanese page at the root", (await page.getAttribute("html", "lang")) === "ja" && (await page.title()).includes("QR"));
    await open(page, "#dlg-result");
    check("camera: payload read", (await text(page, "#res-text")) === CAMERA_TEXT, await text(page, "#res-text"));
    check("camera: recognised as a link, domain shown",
      (await text(page, "#res-kind")) === "URL" && (await text(page, "#res-host")) === "example.com");
    check("camera: open button points to the link and cannot reach the opener",
      (await page.getAttribute("#res-open", "href")) === CAMERA_TEXT && (await page.getAttribute("#res-open", "rel")).includes("noopener"));
    check("camera: immersive stage while scanning", await page.evaluate(() => document.body.classList.contains("scanning")));
    check("camera: the covered page is inert, the status line is not",
      await page.evaluate(() => document.querySelector("header.top").inert && document.querySelector("footer.foot").inert &&
        document.querySelector(".under").inert && !document.getElementById("status").inert));
    await page.click("#res-copy");
    await page.waitForFunction(() => !document.getElementById("toast").hidden);
    check("copy: feedback is shown inside the open sheet and announced there",
      await page.evaluate(() => document.getElementById("toast").parentElement.id === "dlg-result" && !document.getElementById("toast").hidden) &&
      (await page.evaluate(() => navigator.clipboard.readText())) === CAMERA_TEXT);
    await page.waitForFunction(() => document.getElementById("res-live").textContent.length > 0);
    await shot(page, "result-ja");
    await page.click("#res-again");
    await shot(page, "camera-ja");
    const closedAt = Date.now();
    await open(page, "#dlg-result");          // scanning goes on; the same code is shown again only after a pause
    check("camera: same code is not shown again at once, but is after a pause", Date.now() - closedAt > 2500, String(Date.now() - closedAt));
    await page.keyboard.press("Escape");
    await page.waitForFunction(() => !document.getElementById("dlg-result").open);
    check("keyboard: focus goes to the stop button when a camera result is closed", await page.evaluate(() => document.activeElement.id === "btn-stop"));
    // an image without a code while the camera covers the page: the message must be visible
    await page.setInputFiles("#file", FIX + "/nocode.png");
    await page.waitForFunction(() => !document.getElementById("toast").hidden && document.getElementById("status").dataset.tone === "error", null, { timeout: 30000 });
    check("camera running: an error is shown on top of the video", (await text(page, "#toast-text")).length > 10);
    await page.keyboard.press("Escape");
    check("keyboard: Escape stops the camera and focus returns to the start button",
      await page.evaluate(() => !document.body.classList.contains("scanning") && document.activeElement.id === "btn-start" && !document.querySelector("header.top").inert));
    await page.click("#btn-start");
    await page.waitForFunction(() => document.body.classList.contains("scanning") && document.activeElement.id === "btn-stop");
    check("keyboard: focus moves to the stop button when the camera starts", true);
    await page.click("#btn-stop");
    check("camera: stopped, tracks released",
      await page.evaluate(() => !document.getElementById("video").srcObject && !document.body.classList.contains("scanning")));

    // ---- still images
    const pick = (file) => page.setInputFiles("#file", FIX + "/" + file);
    await pick("wifi.png");
    await open(page, "#dlg-result");
    const fields = await text(page, "#res-fields");
    check("image: Wi-Fi fields with escapes",
      (await text(page, "#res-kind")) === "Wi-Fi" && fields.includes("Cafe ;Guest") && fields.includes("p@ss:word"), fields);
    check("image: Wi-Fi has no open button but a password button",
      await page.locator("#res-open").isHidden() && await page.locator("#res-copy-pass").isVisible());
    await shot(page, "wifi-ja");
    await page.click("#res-again");

    await pick("kanji.png");
    await open(page, "#dlg-result");
    check("image: Japanese text", (await text(page, "#res-text")) === "こんにちは、世界 QR", await text(page, "#res-text"));
    await page.click("#res-again");

    await pick("two.png");
    await open(page, "#dlg-result");
    const first = await text(page, "#res-text");
    check("image: two symbols, pager shown", (await text(page, "#res-count")).replace(/\s/g, "") === "1/2");
    await page.click("#res-next");
    const second = await text(page, "#res-text");
    check("image: both payloads", [first, second].sort().join("|") === "first code|https://example.org/second", first + " | " + second);
    await page.click("#res-again");

    await pick("script.png");
    await open(page, "#dlg-result");
    check("image: script link is shown as text, not opened and not rendered",
      (await text(page, "#res-text")).startsWith("javascript:alert") && await page.locator("#res-open").isHidden() &&
      await page.locator("#res-blocked").isVisible() && (await page.locator("#res-text *").count()) === 0);
    await page.click("#res-again");

    await pick("nocode.png");
    await page.waitForFunction(() => document.getElementById("status").dataset.tone === "error", null, { timeout: 30000 });
    check("image without a code: message, no sheet", !(await page.locator("#dlg-result[open]").count()));

    await pick("mixed.png");
    await open(page, "#dlg-result");
    const m1 = await text(page, "#res-text");
    await page.click("#res-next");
    check("image: a dark-on-light and a light-on-dark symbol are both listed",
      [m1, await text(page, "#res-text")].sort().join("|") === "dark on light|light on dark", m1);
    await page.click("#res-again");

    await pick("tiny-photo.png");
    await open(page, "#dlg-result", 90000);
    check("image: very small code in a 12-megapixel photo (second look in tiles)", (await text(page, "#res-text")) === "https://example.com/tiny-code");
    await page.click("#res-again");

    // ---- "open in app" opens what is shown, nothing more
    await pick("mailto.png");
    await open(page, "#dlg-result");
    check("mail link: rebuilt from the fields shown (no hidden to= or bcc=)", (await page.getAttribute("#res-open", "href")) === "mailto:a@example.com?subject=Hi",
      await page.getAttribute("#res-open", "href"));
    await page.click("#res-again");
    await pick("telcode.png");
    await open(page, "#dlg-result");
    check("phone service code: shown, not offered for dialling", await page.locator("#res-open").isHidden());
    await page.click("#res-again");
    await pick("otp.png");
    await open(page, "#dlg-result");
    await page.click("#res-again");
    check("history: a one-time-password secret is not stored", await page.evaluate(() => !localStorage.getItem("fqr.history").includes("JBSWY3DP")));
    const before = Date.now();
    await pick("huge.png");
    await page.waitForFunction(() => document.getElementById("status").dataset.tone === "error");
    check("image of 81 megapixels in a small file: refused before decoding", Date.now() - before < 5000 && !(await page.locator("#dlg-result").evaluate((d) => d.open)));

    // ---- history, settings, theme
    await page.click("#btn-history");
    await open(page, "#dlg-history");
    const n = await page.locator("#his-list li").count();
    check("history holds the scans", n >= 5, String(n));
    check("history: the Wi-Fi password is not stored", await page.evaluate(() => {
      const h = localStorage.getItem("fqr.history");
      return h.includes("Cafe") && !h.includes("p@ss");
    }));
    await shot(page, "history-ja");
    await page.click("#his-list li >> nth=0 >> button");
    await open(page, "#dlg-result");
    check("history entry opens its result", (await text(page, "#res-text")).length > 0);
    await page.click("#res-again");
    await page.click("#btn-settings");
    await open(page, "#dlg-settings");
    await page.uncheck("#set-history");
    await page.click("#dlg-settings [data-close]");
    check("switching history off deletes it", await page.evaluate(() => JSON.parse(localStorage.getItem("fqr.history")).length === 0));
    // a second tab that was opened before the deletion must not bring the history back
    await page.click("#btn-settings");
    await open(page, "#dlg-settings");
    await page.check("#set-history");
    await page.click("#dlg-settings [data-close]");
    await pick("kanji.png"); await open(page, "#dlg-result"); await page.click("#res-again");
    const tab = await page.context().newPage();
    await tab.goto(page.url());
    await page.click("#btn-history"); await open(page, "#dlg-history");
    await page.click("#his-clear"); await page.click("#dlg-history [data-close]");
    await tab.setInputFiles("#file", FIX + "/wifi.png");
    await tab.locator("#dlg-result[open]").waitFor();
    check("history deleted in one tab is not restored by a scan in another", await page.evaluate(() => JSON.parse(localStorage.getItem("fqr.history")).length === 1));
    await tab.evaluate(() => localStorage.setItem("fqr.history", JSON.stringify([{ t: "x", ts: 1e300 }, { t: 5 }, null, { t: "ok", ts: "bad" }])));
    await tab.reload();
    await tab.click("#btn-history");
    await tab.locator("#dlg-history[open]").waitFor();
    check("damaged history entries do not break the history", (await tab.locator("#his-list li").count()) === 2);
    await tab.close();
    await shot(page, "home-ja");
    await page.selectOption("#theme", "dark");
    check("dark theme applied", (await page.getAttribute("html", "data-theme")) === "dark");
    await page.reload();
    check("theme survives a reload", (await page.getAttribute("html", "data-theme")) === "dark");
    await shot(page, "home-ja-dark", true);
    await page.selectOption("#theme", "light");

    // ---- languages: a menu of links, operated with the keyboard
    await page.focus("#lang-menu summary");
    await page.keyboard.press("Enter");
    await page.keyboard.press("ArrowDown");
    await page.keyboard.press("ArrowDown");
    check("language menu: arrow keys do not change the page", page.url() === BASE && await page.evaluate(() => document.getElementById("lang-menu").open));
    await page.keyboard.press("Escape");
    check("language menu: Escape closes it and keeps the focus", await page.evaluate(() => !document.getElementById("lang-menu").open && document.activeElement.tagName === "SUMMARY"));
    for (const [code, lang, word] of [["en", "en", "Start camera"], ["zh", "zh-Hans", "打开摄像头"], ["ko", "ko", "카메라 켜기"],
      ["vi", "vi", "Bật camera"], ["ja", "ja", "カメラを起動"]]) {
      await page.click("#lang-menu summary");
      await Promise.all([page.waitForNavigation(), page.click('#lang-menu a[hreflang="' + lang + '"]')]);
      const okUrl = page.url() === BASE + (code === "ja" ? "" : code + "/");
      check("language " + code + ": url, lang attribute, text",
        okUrl && (await page.getAttribute("html", "lang")) === lang && (await text(page, "#btn-start")).trim() === word,
        page.url() + " " + (await text(page, "#btn-start")));
      if (code !== "ja") await shot(page, "home-" + code, true);
    }
    // ---- narrow screens: nothing may be cut off
    await page.setViewportSize({ width: 320, height: 568 });
    for (const code of ["", "en/", "zh/", "ko/", "vi/"]) {
      await page.goto(BASE + code);
      const over = await page.evaluate(() => document.documentElement.scrollWidth - document.documentElement.clientWidth);
      check("320 px wide, " + (code || "ja/") + ": no horizontal overflow", over <= 0, String(over));
    }
    await shot(page, "home-vi-320");
    await page.setViewportSize({ width: 412, height: 915 });
    await page.goto(BASE);

    // ---- offline
    await page.evaluate(() => navigator.serviceWorker.ready);
    await page.waitForFunction(() => caches.keys().then((k) => k.length > 0));
    await page.waitForTimeout(1500);
    await ctx.setOffline(true);
    await page.reload();
    check("offline: page loads from the service worker", (await text(page, "h1")).length > 0);
    await page.setInputFiles("#file", FIX + "/wifi.png");
    await open(page, "#dlg-result");
    check("offline: decoder works", (await text(page, "#res-kind")) === "Wi-Fi");
    await page.goto(BASE + "en/");
    check("offline: another language page loads", (await page.getAttribute("html", "lang")) === "en");
    await ctx.setOffline(false);
    await ctx.close();
  });

  // ---- a very small code in a full-HD camera picture: read from the middle of the frame at full resolution
  await withBrowser("tiny-camera.y4m", true, async (browser) => {
    const ctx = await browser.newContext({ viewport: { width: 412, height: 915 }, locale: "en-US", permissions: ["camera"] });
    const page = await ctx.newPage();
    watch(page, "tiny");
    await page.goto(BASE + "en/");
    await page.click("#btn-settings");
    await open(page, "#dlg-settings");
    await page.check("#set-hires");          // the camera's full resolution (off by default, see the README)
    await page.click("#dlg-settings [data-close]");
    await page.click("#btn-start");
    await open(page, "#dlg-result", 60000);
    check("camera: very small code (1.2 px per module in a 1920x1080 frame)", (await text(page, "#res-text")) === "https://example.com/tiny-code",
      await page.evaluate(() => document.getElementById("video").videoWidth + "x" + document.getElementById("video").videoHeight));
    await ctx.close();
  });

  // ---- camera without a code: keeps scanning, nothing is reported
  await withBrowser("blank.y4m", true, async (browser) => {
    const ctx = await browser.newContext({ viewport: { width: 1280, height: 800 }, locale: "en-US", permissions: ["camera"] });
    const page = await ctx.newPage();
    watch(page, "blank");
    await page.goto(BASE + "en/");
    await shot(page, "home-en-desktop", true);
    await page.click("#btn-start");
    await page.waitForFunction(() => document.body.classList.contains("scanning"));
    await page.waitForTimeout(4000);
    check("no code in view: still scanning, no result",
      !(await page.locator("#dlg-result[open]").count()) && (await text(page, "#status")) === "Scanning…", await text(page, "#status"));
    await shot(page, "camera-en-desktop");
    // the photo button takes a full-resolution picture and searches it like an image file
    check("camera: photo button offered", await page.locator("#btn-shot").isVisible());
    await page.click("#btn-shot");
    await page.waitForFunction(() => document.getElementById("status").dataset.tone === "error", null, { timeout: 30000 });
    check("camera: photo without a code is searched and reported", (await text(page, "#status")).startsWith("No QR code"), await text(page, "#status"));
    check("settings: high-resolution video is off by default", await page.evaluate(() => !document.getElementById("set-hires").checked));
    await page.click("#btn-stop");
    await ctx.close();
  });

  // ---- camera permission refused
  await withBrowser(null, false, async (browser) => {
    const ctx = await browser.newContext({ viewport: { width: 412, height: 915 }, locale: "en-US" });
    // headless Chromium has no permission prompt to refuse: answer as a browser does when the person says no
    await ctx.addInitScript(() => {
      navigator.mediaDevices.getUserMedia = () => Promise.reject(new DOMException("Permission denied", "NotAllowedError"));
    });
    const page = await ctx.newPage();
    watch(page, "denied");
    await page.goto(BASE + "en/");
    await page.click("#btn-start");
    await page.waitForFunction(() => document.getElementById("status").dataset.tone === "error", null, { timeout: 20000 });
    check("permission refused: explained, start button usable again",
      (await text(page, "#status")).includes("not allowed") && await page.locator("#btn-start").isEnabled(), await text(page, "#status"));
    await ctx.close();
  });

  check("no console errors, page errors, CSP violations or failed requests", problems.length === 0, "\n  " + problems.join("\n  "));
  console.log(failed ? failed + " FAILED" : "e2e: all ok");
  process.exit(failed ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(2); });
