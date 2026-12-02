// Runs Lighthouse (mobile and desktop) on every language page and prints the category scores
// and every audit that does not pass.   node web/tests/lighthouse.cjs [base url]
// Needs: npm i lighthouse; CHROME_PATH (default: the Chromium that Playwright uses).
const { execFileSync } = require("child_process");
const fs = require("fs"), os = require("os"), path = require("path");
const BASE = process.argv[2] || "http://127.0.0.1:8766/fable52-qr-scan/";
const LH = process.env.LIGHTHOUSE || "lighthouse";
const CHROME = process.env.CHROME_PATH || "/opt/pw-browsers/chromium";
const PAGES = (process.env.LH_PAGES || ",en/,zh/,ko/,vi/").split(",");
const FORMS = (process.env.LH_FORMS || "mobile,desktop").split(",");
let worst = 100;
for (const page of PAGES) {
  for (const form of FORMS) {
    const out = path.join(os.tmpdir(), "lh-" + (page.replace("/", "") || "ja") + "-" + form + ".json");
    const args = [BASE + page, "--quiet", "--output=json", "--output-path=" + out, "--only-categories=performance,accessibility,best-practices,seo",
      "--chrome-flags=--headless=new --no-sandbox --disable-gpu" + (process.env.LH_PROXY ? " --proxy-server=" + process.env.LH_PROXY : "")];
    if (form === "desktop") args.push("--preset=desktop");
    try {
      execFileSync(LH, args, { stdio: ["ignore", "ignore", "pipe"], env: Object.assign({}, process.env, { CHROME_PATH: CHROME }), timeout: 240000 });
    } catch (e) { console.log((page || "ja/") + " " + form + ": lighthouse failed: " + String(e.stderr || e.message).slice(0, 300)); worst = 0; continue; }
    const r = JSON.parse(fs.readFileSync(out, "utf8"));
    const s = Object.fromEntries(Object.entries(r.categories).map(([k, v]) => [k, Math.round(v.score * 100)]));
    worst = Math.min(worst, ...Object.values(s));
    const m = r.audits;
    console.log(`${(page || "ja/").padEnd(4)} ${form.padEnd(8)} perf ${s.performance}  a11y ${s.accessibility}  best ${s["best-practices"]}  seo ${s.seo}` +
      `   FCP ${Math.round(m["first-contentful-paint"].numericValue)} ms  LCP ${Math.round(m["largest-contentful-paint"].numericValue)} ms` +
      `  TBT ${Math.round(m["total-blocking-time"].numericValue)} ms  CLS ${m["cumulative-layout-shift"].numericValue.toFixed(3)}`);
    for (const cat of Object.values(r.categories)) {
      for (const ref of cat.auditRefs) {
        const a = m[ref.id];
        if (a.score !== null && a.score < 1 && ref.weight > 0 && a.scoreDisplayMode !== "informative") console.log(`       - [${cat.id}] ${a.id}: ${a.title} (${a.displayValue || a.score})`);
      }
    }
  }
}
console.log(worst === 100 ? "lighthouse: every category 100" : "lighthouse: lowest category score " + worst);
process.exit(worst === 100 ? 0 : 1);
