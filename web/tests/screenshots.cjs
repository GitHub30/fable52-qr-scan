// Screenshots of the running app for the web app manifest (richer install dialog)
// and the structured data: src/assets/screenshot-narrow.png (824x1830) and
// screenshot-wide.png (2560x1600). Uses the fake camera of the E2E test.
//
//   python3 web/tests/make_fixtures.py /tmp/fqr-fixtures
//   node web/tests/serve.cjs 8766 &
//   BASE_URL=http://127.0.0.1:8766/fable52-qr-scan/ node web/tests/screenshots.cjs
const path = require("path");
const { execFileSync } = require("child_process");
const { chromium } = require("playwright");

const BASE = process.env.BASE_URL || "http://127.0.0.1:8766/fable52-qr-scan/";
const FIX = process.env.FIXTURES || "/tmp/fqr-fixtures";
const OUT = path.join(__dirname, "..", "src", "assets");

async function shot(name, viewport, mobile, prepare) {
  const browser = await chromium.launch({
    args: ["--use-fake-device-for-media-stream", "--use-fake-ui-for-media-stream",
      "--use-file-for-fake-video-capture=" + path.join(FIX, "camera.y4m")],
  });
  const ctx = await browser.newContext({ viewport, deviceScaleFactor: 2, isMobile: mobile, hasTouch: mobile,
    permissions: ["camera"], colorScheme: "light", locale: "en-US" });
  const page = await ctx.newPage();
  await page.goto(BASE + "en/");
  await prepare(page);
  await page.waitForTimeout(600);
  await page.screenshot({ path: path.join(OUT, name), timeout: 15000 });
  await browser.close();
  // 256 colours are plenty for the install dialog and keep the files small
  execFileSync("python3", ["-c", "import sys\nfrom PIL import Image\nImage.open(sys.argv[1]).convert('RGB').quantize(256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.FLOYDSTEINBERG).save(sys.argv[1], optimize=True)",
    path.join(OUT, name)]);
  console.log("wrote", name);
}

(async () => {
  // phone: the camera fills the screen and the result sheet is open
  await shot("screenshot-narrow.png", { width: 412, height: 915 }, true, async (page) => {
    await page.click("#btn-start");
    await page.waitForSelector("#dlg-result[open]", { timeout: 20000 });
  });
  // desktop: the page with the scanner running (continuous mode: the result is shown as a toast)
  await shot("screenshot-wide.png", { width: 1280, height: 800 }, false, async (page) => {
    await page.evaluate(() => localStorage.setItem("fqr.settings", JSON.stringify({ continuous: true, vibrate: false, history: false })));
    await page.reload();
    await page.click("#btn-start");
    await page.waitForFunction(() => !document.getElementById("toast").hidden, null, { timeout: 20000 });
  });
})().catch((e) => { console.error(e); process.exit(1); });
