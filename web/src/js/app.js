// fqr Scan: page logic. The camera stream is shown in a <video>; frames are
// handed to a worker that runs the fqr decoder (WebAssembly). Decoded text is
// only ever written with textContent, and links are opened by the person, never
// by the app.
import { classify, forHistory } from "./payload.js";

const $ = (id) => document.getElementById(id);
const T = JSON.parse($("i18n").textContent);
const BASE = new URL("../", import.meta.url).href;      // site root
const SCAN_SIDES = [640, 800, 1024];                     // long side of the frames handed to the decoder
const STILL_MAX_PIXELS = 4e6;
const IMAGE_MAX_PIXELS = 50e6;                            // larger pictures are refused before they are decoded
const STILL_BUDGET = 12000;                               // ms after which the search in tiles is given up
const INIT_TIMEOUT = 30000, PLAY_TIMEOUT = 10000;         // ms: loading the decoder, first picture of the camera
const JOB_TIMEOUT = { frame: 15000, image: 45000 };       // ms without an answer after which the worker is replaced
const TILE = 1800, TILE_OVERLAP = 320;                   // large photos: second look in tiles at full resolution
const HISTORY_MAX = 50, TEXT_MAX = 4000;

const el = {
  body: document.body, stage: $("stage"), video: $("video"), overlay: $("overlay"), reticle: $("reticle"),
  placeholder: $("placeholder"), hint: $("hint"), hud: $("hud"), status: $("status"), file: $("file"),
  start: $("btn-start"), stop: $("btn-stop"), image: $("btn-image"), image2: $("btn-image2"),
  torch: $("btn-torch"), flip: $("btn-flip"), shot: $("btn-shot"), setHires: $("set-hires"), zoomWrap: $("zoom-wrap"), zoom: $("zoom"), zoomOut: $("zoom-out"),
  history: $("btn-history"), settings: $("btn-settings"), install: $("btn-install"),
  langMenu: $("lang-menu"), theme: $("theme"), toast: $("toast"), toastText: $("toast-text"), toastAction: $("toast-action"),
  dlgResult: $("dlg-result"), dlgHistory: $("dlg-history"), dlgSettings: $("dlg-settings"),
  resKind: $("res-kind"), resFields: $("res-fields"), resText: $("res-text"), resCaution: $("res-caution"),
  resHost: $("res-host"), resBlocked: $("res-blocked"), resCopy: $("res-copy"), resCopyPass: $("res-copy-pass"),
  resOpen: $("res-open"), resShare: $("res-share"), resMeta: $("res-meta"), resPager: $("res-pager"),
  resPrev: $("res-prev"), resNext: $("res-next"), resCount: $("res-count"), resLive: $("res-live"),
  hisList: $("his-list"), hisEmpty: $("his-empty"), hisClear: $("his-clear"),
  setContinuous: $("set-continuous"), setVibrate: $("set-vibrate"), setHistory: $("set-history"),
};

// ---------------------------------------------------------------- storage
const store = {
  get(key, fallback) {
    try {
      const v = localStorage.getItem(key);
      return v === null ? fallback : JSON.parse(v);
    } catch (e) {
      return fallback;
    }
  },
  set(key, value) {
    try { localStorage.setItem(key, JSON.stringify(value)); } catch (e) { /* private mode, quota */ }
  },
};
// Settings and history are shared by every tab and window of the app: they are read again
// before each change and when another tab changes them, so that a deletion in one tab is
// not undone by the next scan in another.
const settings = { continuous: false, vibrate: true, history: true, hd: false };
let history = [];
function loadSettings() {
  const v = store.get("fqr.settings", {});
  for (const k of Object.keys(settings)) if (v && typeof v[k] === "boolean") settings[k] = v[k];
}
function loadHistory() {
  const v = store.get("fqr.history", []);
  history = (Array.isArray(v) ? v : []).filter((x) => x && typeof x.t === "string")
    .map((x) => ({ t: x.t.slice(0, TEXT_MAX), ts: Number.isFinite(x.ts) && Math.abs(x.ts) < 8e15 ? x.ts : 0 })).slice(0, HISTORY_MAX);
}
loadSettings();
loadHistory();

// ---------------------------------------------------------------- small UI helpers
function setStatus(key, tone) {
  el.status.textContent = T[key] || key;
  if (tone) el.status.dataset.tone = tone; else delete el.status.dataset.tone;
  // while the camera fills the screen the status line is behind it
  if (tone === "error" && el.body.classList.contains("scanning")) toast(T[key] || key);
}

let toastTimer = 0, offer = null;        // offer: a toast with a button that waits for an answer
function toast(text, action) {
  clearTimeout(toastTimer);
  if (action) offer = { text, action };
  // An open modal dialog makes everything outside it inert and covers it: show the toast inside the dialog.
  const host = document.querySelector("dialog[open]") || el.body;
  if (el.toast.parentElement !== host) host.append(el.toast);
  el.toastText.textContent = text;
  el.toastAction.hidden = !action;
  if (action) {
    el.toastAction.textContent = action.label;
    el.toastAction.onclick = () => { el.toast.hidden = true; offer = null; action.run(); };
  }
  el.toast.hidden = false;
  // a short message must not replace a pending offer for good
  if (!action) toastTimer = setTimeout(() => { el.toast.hidden = true; if (offer) toast(offer.text, offer.action); }, 2600);
}

function openDialog(d) {
  if (d.open) return;
  if (typeof d.showModal === "function") d.showModal(); else d.setAttribute("open", "");
}
function closeDialog(d) {
  if (!d.open) return;
  if (typeof d.close === "function") d.close(); else { d.removeAttribute("open"); d.dispatchEvent(new Event("close")); }
}
for (const d of [el.dlgResult, el.dlgHistory, el.dlgSettings]) {
  d.addEventListener("click", (e) => {
    if (e.target === d || e.target.closest("[data-close]")) closeDialog(d);   // backdrop or a close button
  });
  d.addEventListener("close", () => { if (el.toast.parentElement === d) el.body.append(el.toast); });
}

// ---------------------------------------------------------------- theme and language
const THEME_COLOR = { light: "#f5f7fa", dark: "#0b0f15" };
function applyTheme(mode) {
  const root = document.documentElement;
  if (mode === "light" || mode === "dark") root.dataset.theme = mode; else delete root.dataset.theme;
  document.querySelectorAll('meta[name="theme-color"]').forEach((m) => {
    const own = m.media.includes("dark") ? "dark" : "light";
    m.content = THEME_COLOR[mode === "light" || mode === "dark" ? mode : own];
  });
}
{
  const saved = store.get("fqr.theme", "auto");
  el.theme.value = ["auto", "light", "dark"].includes(saved) ? saved : "auto";
  applyTheme(el.theme.value);
  el.theme.addEventListener("change", () => { store.set("fqr.theme", el.theme.value); applyTheme(el.theme.value); });
  // language menu: a list of links (a <select> would change the page on every arrow key)
  const summary = el.langMenu.querySelector("summary");
  document.addEventListener("click", (e) => { if (el.langMenu.open && !el.langMenu.contains(e.target)) el.langMenu.open = false; });
  el.langMenu.addEventListener("focusout", (e) => {
    if (el.langMenu.open && e.relatedTarget && !el.langMenu.contains(e.relatedTarget)) el.langMenu.open = false;
  });
  el.langMenu.addEventListener("keydown", (e) => {
    if (e.key === "Escape" && el.langMenu.open) { el.langMenu.open = false; summary.focus(); e.stopPropagation(); }
  });
}

// ---------------------------------------------------------------- decoding worker
let worker = null, ready = null, workerCaps = { offscreen: false };
const jobs = new Map();
let jobSeq = 0;

function dropWorker(reason) {
  if (worker) worker.terminate();
  worker = null; ready = null;
  for (const j of jobs.values()) j.reject(new Error(reason));
  jobs.clear();
}

function ensureWorker() {
  if (ready) return ready;
  ready = new Promise((resolve, reject) => {
    let w;
    try { w = new Worker(BASE + "js/worker.js"); } catch (e) { reject(e); return; }
    worker = w;
    w.onmessage = (ev) => {
      const m = ev.data || {};
      if (m.type === "ready") { workerCaps = m; resolve(m); return; }
      if (m.type === "fatal") {
        // the WebAssembly instance is gone (out of memory, trap): start afresh on the next job
        const pending = !jobs.size;
        dropWorker(m.message || "worker");
        if (pending) reject(new Error(m.message || "worker"));
        return;
      }
      const j = jobs.get(m.id);
      if (j) { jobs.delete(m.id); j.resolve(m); }
    };
    w.onerror = (e) => { e.preventDefault(); if (worker === w) dropWorker("worker error"); reject(new Error("worker error")); };
    w.postMessage({ type: "init" });
    // a download that stalls must not leave the app waiting for ever
    const timer = setTimeout(() => { if (worker === w) dropWorker("worker timeout"); reject(new Error("worker error")); }, INIT_TIMEOUT);
    w.addEventListener("message", (ev) => { if (ev.data && ev.data.type === "ready") clearTimeout(timer); });
    w.addEventListener("error", () => clearTimeout(timer));
  });
  ready.catch(() => { ready = null; });
  return ready;
}

async function scanJob(msg, transfer) {
  await ensureWorker();
  return new Promise((resolve, reject) => {
    const id = ++jobSeq, w = worker;
    // a worker that stops answering is replaced (the next job starts a new one)
    const timer = setTimeout(() => { if (jobs.has(id) && worker === w) dropWorker("worker timeout"); }, JOB_TIMEOUT[msg.type] || 15000);
    jobs.set(id, { resolve: (v) => { clearTimeout(timer); resolve(v); }, reject: (e) => { clearTimeout(timer); reject(e); } });
    w.postMessage(Object.assign({ id }, msg), transfer || []);
  });
}

// ---------------------------------------------------------------- camera
const cam = { stream: null, track: null, facing: "environment", scanning: false, paused: false, busy: false,
  wanted: false, bitmapOk: true, misses: 0, lastText: "", lastAt: 0, wake: null, zoomBusy: false, zoomNext: null,
  session: 0, side: SCAN_SIDES.length - 1, cost: 0 };
let grabCanvas = null, grabCtx = null, overlayTimer = 0;
const immersive = window.matchMedia("(max-width: 640px), (display-mode: fullscreen), (display-mode: standalone)");
function coverPage() {
  const on = cam.scanning && immersive.matches;
  document.querySelectorAll("header.top, .hero, .under, .privacy, main > section.block, footer.foot").forEach((n) => { n.inert = on; });
}
if (immersive.addEventListener) immersive.addEventListener("change", coverPage);

function cameraError(err) {
  const n = err && err.name;
  if (n === "NotAllowedError" || n === "SecurityError") return "err_permission";
  if (n === "NotFoundError" || n === "OverconstrainedError" || n === "DevicesNotFoundError") return "err_notfound";
  if (n === "NotReadableError" || n === "AbortError" || n === "TrackStartError") return "err_inuse";
  if (n === "NotSupportedError" || n === "TypeError") return "err_unsupported";
  return "err_generic";
}

async function startCamera() {
  if (cam.scanning || cam.starting) return;
  if (!window.isSecureContext) { setStatus("err_insecure", "error"); return; }
  if (!navigator.mediaDevices || !navigator.mediaDevices.getUserMedia) { setStatus("err_unsupported", "error"); return; }
  cam.starting = true;
  cam.wanted = true;
  let session = ++cam.session;
  const done = () => { if (cam.startOwner === session) { cam.startOwner = 0; cam.starting = false; el.start.disabled = false; } };
  cam.startOwner = session;
  setStatus("status_starting");
  el.start.disabled = true;
  ensureWorker().catch(() => {});          // load the decoder while the permission prompt is open
  try {
    const stream = await navigator.mediaDevices.getUserMedia({
      audio: false,
      // The camera is opened at a modest size, exactly as phones expect for their default
      // (multi-lens) camera; the resolution is raised afterwards on the open track. Asking for 4K
      // here can make a phone pick a camera mode without lens switching, that is without optical zoom.
      video: Object.assign(cam.deviceId ? { deviceId: { exact: cam.deviceId } } : { facingMode: { ideal: cam.facing } },
        { width: { ideal: 1280 }, height: { ideal: 720 } }),
    });
    if (!cam.wanted || document.hidden) { stream.getTracks().forEach((t) => t.stop()); return; }
    // The page was hidden and shown again while the permission prompt was open: the camera is
    // still wanted, so this stream is used.
    if (session !== cam.session) { session = ++cam.session; cam.startOwner = session; }
    cam.stream = stream;
    cam.track = stream.getVideoTracks()[0];
    cam.track.addEventListener("ended", () => { if (cam.stream === stream) stopCamera(); });
    await raiseResolution(cam.track);
    if (session !== cam.session) return;
    el.video.srcObject = stream;
    // a camera that never delivers a picture must not leave the app at "starting"
    let timer = 0;
    await Promise.race([el.video.play(), new Promise((resolve, reject) => {
      timer = setTimeout(() => reject(new DOMException("no picture", "NotReadableError")), PLAY_TIMEOUT);
    })]).finally(() => clearTimeout(timer));
    if (session !== cam.session) return;
    cam.scanning = true; cam.misses = 0; cam.failures = 0;
    cam.paused = !!document.querySelector("dialog[open]");      // a result is still on the screen
    el.body.classList.add("scanning");
    el.placeholder.hidden = true; el.hud.hidden = false; el.reticle.hidden = false; el.hint.hidden = false;
    coverPage();
    el.stop.focus({ preventScroll: true });       // the start button is hidden now
    setupControls();
    requestWake();
    // The camera is on: the stop button works from here, also while the decoder is still loading.
    done();
    await ensureWorker();
    if (session !== cam.session || !cam.scanning) return;       // stopped in the meantime
    setStatus("status_scanning");
    loop();
  } catch (err) {
    if (session !== cam.session) return;      // stopped or hidden in the meantime: not an error of the camera
    releaseStream();
    cam.wanted = false;
    cam.deviceId = "";                      // a camera that was picked by hand may be gone
    setStatus(err && err.message === "worker error" ? "err_engine" : (err && err.name ? cameraError(err) : "err_engine"), "error");
  } finally {
    done();
    // The page was hidden and shown again (or the camera switched) while this start was under way:
    // that start was dropped, the camera is still wanted.
    if (session !== cam.session && cam.wanted && !cam.scanning && !cam.starting && !document.hidden) startCamera();
  }
}

const zoomRange = (track) => {
  try { const z = track.getCapabilities().zoom; return z && z.max > z.min ? z.max - z.min : 0; } catch (e) { return 0; }
};
// More pixels for small codes, but never at the price of the zoom: if the camera loses (part of)
// its zoom range at the higher resolution, the size it was opened with is restored.
async function raiseResolution(track) {
  cam.upscaled = false;
  if (!settings.hd || typeof track.applyConstraints !== "function") return;
  const before = zoomRange(track);
  for (const [w, h] of [[3840, 2160], [1920, 1080]]) {
    try {
      await track.applyConstraints({ width: { ideal: w }, height: { ideal: h } });
      if (zoomRange(track) >= before) { cam.upscaled = true; return; }
    } catch (e) { /* next size */ }
  }
  await lowerResolution(track);
}
async function lowerResolution(track) {
  cam.upscaled = false;
  try { await track.applyConstraints({ width: { ideal: 1280 }, height: { ideal: 720 } }); } catch (e) { /* stays */ }
}

function releaseStream() {
  if (cam.stream) cam.stream.getTracks().forEach((t) => t.stop());
  cam.stream = null; cam.track = null;
  el.video.srcObject = null;
  cam.scanning = false;
  el.body.classList.remove("scanning");
  el.placeholder.hidden = false; el.hud.hidden = true; el.reticle.hidden = true; el.hint.hidden = true;
  el.torch.hidden = true; el.torch.setAttribute("aria-pressed", "false"); el.zoomWrap.hidden = true; el.shot.hidden = true;
  clearOverlay();
  coverPage();
  if (cam.wake) { cam.wake.release().catch(() => {}); cam.wake = null; }
}

function stopCamera(keepWanted) {
  cam.session++;
  if (!keepWanted) cam.wanted = false;
  releaseStream();
  if (worker) worker.postMessage({ type: "reset" });
  if (!keepWanted) {
    setStatus("status_idle");
    if (!document.querySelector("dialog[open]")) el.start.focus({ preventScroll: true });
  }
}

async function requestWake() {
  try {
    if ("wakeLock" in navigator && !cam.wake) cam.wake = await navigator.wakeLock.request("screen");
  } catch (e) { /* not allowed: the screen may dim, nothing else */ }
}

async function setupControls() {
  const track = cam.track;
  let caps = {};
  try { caps = typeof track.getCapabilities === "function" ? track.getCapabilities() : {}; } catch (e) { caps = {}; }
  el.torch.hidden = !caps.torch;
  cam.caps = caps;
  el.shot.hidden = typeof window.ImageCapture !== "function";
  // keep refocusing (some cameras start with a fixed focus)
  const now = track.getSettings ? track.getSettings() : {};
  if (Array.isArray(caps.focusMode) && caps.focusMode.includes("continuous") && now.focusMode !== "continuous") {
    track.applyConstraints({ advanced: [{ focusMode: "continuous" }] }).catch(() => {});
  }
  if (caps.zoom && caps.zoom.max > caps.zoom.min) {
    const cur = (track.getSettings && track.getSettings().zoom) || caps.zoom.min;
    el.zoom.min = String(caps.zoom.min);
    el.zoom.max = String(caps.zoom.max);      // the whole range: on phones the upper part is the tele lens
    el.zoom.step = String(caps.zoom.step || 0.1);
    el.zoom.value = String(cur);
    el.zoomOut.textContent = Number(cur).toFixed(1) + "×";
    el.zoomWrap.hidden = false;
  } else {
    el.zoomWrap.hidden = true;
  }
  try {
    const devices = await navigator.mediaDevices.enumerateDevices();
    el.flip.hidden = devices.filter((d) => d.kind === "videoinput").length < 2;
  } catch (e) {
    el.flip.hidden = true;
  }
}

async function applyZoom() {
  if (cam.zoomBusy) return;
  cam.zoomBusy = true;
  while (cam.zoomNext !== null && cam.track) {
    const z = cam.zoomNext;
    cam.zoomNext = null;
    try {
      await cam.track.applyConstraints({ advanced: [{ zoom: z }] });
    } catch (e) {
      // refused at the raised resolution: go back to the size the camera was opened with and try once more
      if (!cam.upscaled) break;
      await lowerResolution(cam.track);
      try { await cam.track.applyConstraints({ advanced: [{ zoom: z }] }); } catch (e2) { break; }
    }
  }
  cam.zoomBusy = false;
}

function loop() {
  if (!cam.scanning) return;
  const next = () => { tick().finally(loop); };
  if (typeof el.video.requestVideoFrameCallback === "function") el.video.requestVideoFrameCallback(next);
  else requestAnimationFrame(next);
}

async function tick() {
  const v = el.video;
  if (!cam.scanning || cam.paused || cam.busy || document.hidden || v.readyState < 2 || !v.videoWidth) return;
  cam.busy = true;
  const session = cam.session;
  try {
    const vw = v.videoWidth, vh = v.videoHeight, side = SCAN_SIDES[cam.side];
    const s = Math.min(1, side / Math.max(vw, vh));
    const deep = cam.misses % 8 === 7;
    // Usually the whole picture, reduced. Every eighth frame without a result gets the full search,
    // on the middle of the picture at the camera's own resolution (very small codes).
    let sx = 0, sy = 0, sw = vw, sh = vh;
    // Every other frame in between is that same middle part with the quick search.
    const crop = !deep && s < 1 && cam.misses % 2 === 1;
    if ((deep || crop) && s < 1) { sw = Math.min(vw, side); sh = Math.min(vh, side); sx = (vw - sw) >> 1; sy = (vh - sh) >> 1; }
    const k = deep || crop ? 1 : s;
    const w = Math.max(21, Math.round(sw * k)), h = Math.max(21, Math.round(sh * k));
    let msg = null, transfer = null;
    if (workerCaps.offscreen && cam.bitmapOk && typeof createImageBitmap === "function") {
      try {
        const bmp = await createImageBitmap(v, sx, sy, sw, sh, { resizeWidth: w, resizeHeight: h, resizeQuality: "low" });
        msg = { bitmap: bmp }; transfer = [bmp];
      } catch (e) {
        cam.bitmapOk = false;
      }
    }
    if (!msg) {
      if (!grabCanvas) {
        grabCanvas = document.createElement("canvas");
        grabCtx = grabCanvas.getContext("2d", { willReadFrequently: true, alpha: false });
      }
      if (grabCanvas.width !== w || grabCanvas.height !== h) { grabCanvas.width = w; grabCanvas.height = h; }
      grabCtx.drawImage(v, sx, sy, sw, sh, 0, 0, w, h);
      const d = grabCtx.getImageData(0, 0, w, h);
      msg = { rgba: d.data.buffer, w, h }; transfer = [d.data.buffer];
    }
    msg.type = "frame";
    msg.deep = deep;
    msg.crop = crop;
    const res = await scanJob(msg, transfer);
    cam.failures = 0;                    // only failures in a row count
    if (session !== cam.session || !cam.scanning) return;
    if (res.error === "size" || res.w !== w || res.h !== h) cam.bitmapOk = false;   // the browser ignored the crop / resize: use the canvas path
    if (res.results.length && res.w === w && res.h === h) {
      // corners in the coordinates of the video frame
      for (const r of res.results) {
        for (let i = 0; i < 8; i += 2) { r.corners[i] = sx + r.corners[i] * sw / w; r.corners[i + 1] = sy + r.corners[i + 1] * sh / h; }
      }
      res.w = vw; res.h = vh;
      onCameraResult(res);
    } else {
      cam.misses++;
      // Slow device: scan smaller frames, so that the picture is searched several times a second.
      // (Frames with the full search are left out of the average.)
      if (!msg.deep && !msg.crop && res.ms > 0) {
        cam.cost = cam.cost ? 0.8 * cam.cost + 0.2 * res.ms : res.ms;
        if (cam.cost > 140 && cam.side > 0) { cam.side--; cam.cost = 0; }
        else if (cam.cost < 35 && cam.side < SCAN_SIDES.length - 1) { cam.side++; cam.cost = 0; }
      }
    }
  } catch (err) {
    if (session === cam.session && cam.scanning) {
      // the worker died: the next frame starts a new one; give up after repeated failures
      cam.failures = (cam.failures || 0) + 1;
      if (cam.failures > 3) { stopCamera(); setStatus("err_engine", "error"); }
    }
  } finally {
    cam.busy = false;
  }
}

function onCameraResult(res) {
  cam.failures = 0;
  cam.misses = 0;
  const r = res.results[0];
  drawOutline(r.corners, res.w, res.h);
  const now = Date.now();
  if (settings.continuous) {
    if (r.text === cam.lastText && now - cam.lastAt < 3000) { cam.lastAt = now; return; }
    cam.lastText = r.text; cam.lastAt = now;
    notify();
    remember(r.text);
    toast(r.text.length > 80 ? r.text.slice(0, 80) + "…" : r.text);
    return;
  }
  // the code that was just shown stays in view for a moment after its sheet is closed
  if (r.text === cam.lastText && now - cam.lastAt < 3000) return;
  cam.paused = true;
  cam.lastText = r.text;
  notify();
  remember(r.text);
  showResults(res.results.slice(0, 1), res.ms);
}

function notify() {
  setStatus("status_found", "ok");
  if (settings.vibrate && navigator.vibrate) { try { navigator.vibrate(40); } catch (e) { /* ignored */ } }
}

function clearOverlay() {
  clearTimeout(overlayTimer);
  const c = el.overlay, g = c.getContext("2d");
  g.clearRect(0, 0, c.width, c.height);
}

// outline of the symbol on top of the video (the video is shown with object-fit: cover)
function drawOutline(corners, w, h) {
  const c = el.overlay, cw = c.clientWidth, ch = c.clientHeight, dpr = Math.min(window.devicePixelRatio || 1, 3);
  if (!cw || !ch) return;
  if (c.width !== Math.round(cw * dpr) || c.height !== Math.round(ch * dpr)) { c.width = Math.round(cw * dpr); c.height = Math.round(ch * dpr); }
  const g = c.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, cw, ch);
  const s = Math.max(cw / w, ch / h), ox = (cw - w * s) / 2, oy = (ch - h * s) / 2;
  g.beginPath();
  for (let i = 0; i < 4; i++) {
    const x = ox + corners[2 * i] * s, y = oy + corners[2 * i + 1] * s;
    if (i) g.lineTo(x, y); else g.moveTo(x, y);
  }
  g.closePath();
  g.lineWidth = 4; g.lineJoin = "round";
  g.strokeStyle = "#3ddc84"; g.fillStyle = "rgba(61, 220, 132, .18)";
  g.fill(); g.stroke();
  clearTimeout(overlayTimer);
  overlayTimer = setTimeout(clearOverlay, 900);
}

// ---------------------------------------------------------------- still images
async function scanImage(blob) {
  if (!blob || (blob.type && !blob.type.startsWith("image/")) || blob.size > 60e6) { setStatus("err_image", "error"); return; }
  setStatus("status_image");
  let source = null, url = "";
  try {
    // The size is read first, through an <img> (which does not decode the pixels yet): a small file
    // can hold a picture of hundreds of megapixels, and decoding that takes gigabytes of memory.
    url = URL.createObjectURL(blob);
    const img = await new Promise((resolve, reject) => {
      const im = new Image();
      im.onload = () => resolve(im); im.onerror = reject; im.src = url;
    });
    if (img.naturalWidth * img.naturalHeight > IMAGE_MAX_PIXELS) { setStatus("err_image", "error"); return; }
    try {
      source = await createImageBitmap(blob);
    } catch (e) {
      source = img;
    }
    const sw = source.width || source.naturalWidth, sh = source.height || source.naturalHeight;
    if (!sw || !sh) throw new Error("empty image");
    const began = performance.now();
    const c = document.createElement("canvas");
    const g = c.getContext("2d", { willReadFrequently: true });
    // a part of the picture, reduced to at most 4 megapixels, through the decoder
    const look = async (x0, y0, pw, ph, quick) => {
      const k = Math.min(1, Math.sqrt(STILL_MAX_PIXELS / (pw * ph)));
      const w = Math.max(1, Math.round(pw * k)), h = Math.max(1, Math.round(ph * k));
      c.width = w; c.height = h;
      g.fillStyle = "#fff"; g.fillRect(0, 0, w, h);          // transparent images: a white background
      g.drawImage(source, x0, y0, pw, ph, 0, 0, w, h);
      const d = g.getImageData(0, 0, w, h);
      return scanJob({ type: "image", rgba: d.data.buffer, w, h, quick }, [d.data.buffer]);
    };
    let res;
    try {
      res = await look(0, 0, sw, sh, false);
      if (!res.results.length && sw * sh > STILL_MAX_PIXELS) {
        // The photo was reduced for the first look, which loses very small codes:
        // go over it again in overlapping tiles at full resolution.
        const nx = Math.min(4, Math.ceil(sw / TILE)), ny = Math.min(4, Math.ceil(sh / TILE));
        const tw = Math.min(sw, Math.ceil(sw / nx) + TILE_OVERLAP), th = Math.min(sh, Math.ceil(sh / ny) + TILE_OVERLAP);
        const found = new Map();
        for (let ty = 0; ty < ny; ty++) {
          for (let tx = 0; tx < nx; tx++) {
            if (performance.now() - began > STILL_BUDGET) break;      // a picture full of square patterns: give up in time
            const x0 = nx > 1 ? Math.round(tx * (sw - tw) / (nx - 1)) : 0, y0 = ny > 1 ? Math.round(ty * (sh - th) / (ny - 1)) : 0;
            const part = await look(x0, y0, tw, th, true);
            for (const r of part.results) if (!found.has(r.text)) found.set(r.text, r);
            res.ms += part.ms;
          }
        }
        res.results = [...found.values()];
      }
    } catch (e) {
      setStatus("err_engine", "error");
      return;
    }
    if (!res.results.length) { setStatus("no_code_in_image", "error"); return; }
    notify();
    for (const r of res.results) remember(r.text);
    cam.paused = true;
    showResults(res.results, res.ms);
  } catch (err) {
    setStatus("err_image", "error");
  } finally {
    if (source && typeof source.close === "function") source.close();
    if (url) URL.revokeObjectURL(url);
  }
}

// ---------------------------------------------------------------- result sheet
const shown = { list: [], index: 0, ms: 0 };

function addRow(dl, label, value) {
  const dt = document.createElement("dt"), dd = document.createElement("dd");
  dt.textContent = label; dd.textContent = value;
  dl.append(dt, dd);
}

function renderResult() {
  const r = shown.list[shown.index];
  const c = classify(r.text);
  el.resKind.textContent = T["kind_" + c.kind] || "";
  el.resFields.replaceChildren();
  for (const [key, value] of c.fields) addRow(el.resFields, T[key] || key, value);
  el.resFields.hidden = !c.fields.length;
  el.resText.textContent = r.text;
  el.resCaution.hidden = c.kind !== "url";
  el.resHost.textContent = c.host;
  el.resBlocked.hidden = !c.blocked;
  if (c.href) {
    el.resOpen.href = c.href;
    el.resOpen.textContent = c.kind === "url" ? T.open_link : T.open_app;
    el.resOpen.hidden = false;
  } else {
    el.resOpen.removeAttribute("href");
    el.resOpen.hidden = true;
  }
  el.resCopyPass.hidden = !c.secret;
  el.resCopyPass.onclick = () => copyText(c.secret);
  el.resShare.hidden = typeof navigator.share !== "function";
  el.resPager.hidden = shown.list.length < 2;
  el.resCount.textContent = (shown.index + 1) + " / " + shown.list.length;
  el.resMeta.replaceChildren();
  if (r.version) {
    const flags = [r.inverted ? T.f_inverted : "", r.mirrored ? T.f_mirrored : "", r.gs1 ? "GS1" : ""].filter(Boolean).join(", ");
    addRow(el.resMeta, T.d_symbol, (r.micro ? "Micro QR M" + r.version : "QR " + r.version + " (" + (17 + 4 * r.version) + "×" + (17 + 4 * r.version) + ")") + (flags ? " · " + flags : ""));
    if (r.ec && r.ec !== "-") addRow(el.resMeta, T.d_ec, r.ec);
    if (r.bytes) addRow(el.resMeta, T.d_bytes, String(r.bytes.length));
    if (r.frames > 1) addRow(el.resMeta, T.d_frames, String(r.frames));
    if (shown.ms) addRow(el.resMeta, T.d_time, shown.ms.toFixed(1) + " ms");
  }
  el.resMeta.parentElement.hidden = !r.version;
}

function showResults(list, ms) {
  shown.list = list; shown.index = 0; shown.ms = ms || 0;
  renderResult();
  openDialog(el.dlgResult);
  el.resCopy.focus();
}

async function copyText(text) {
  try {
    await navigator.clipboard.writeText(text);
    toast(T.copied);
    el.resLive.textContent = "";
    setTimeout(() => { el.resLive.textContent = T.copied; }, 50);      // announced by screen readers
  } catch (e) {
    // no clipboard permission: select the text so that it can be copied by hand
    const range = document.createRange();
    range.selectNodeContents(el.resText);
    const sel = getSelection();
    sel.removeAllRanges(); sel.addRange(range);
  }
}

el.resCopy.addEventListener("click", () => copyText(shown.list[shown.index].text));
el.resShare.addEventListener("click", () => {
  navigator.share({ text: shown.list[shown.index].text }).catch(() => {});
});
el.resPrev.addEventListener("click", () => { shown.index = (shown.index + shown.list.length - 1) % shown.list.length; renderResult(); });
el.resNext.addEventListener("click", () => { shown.index = (shown.index + 1) % shown.list.length; renderResult(); });
el.dlgResult.addEventListener("close", () => {
  cam.paused = false; cam.misses = 0; cam.lastAt = Date.now();
  el.resLive.textContent = "";
  if (worker) worker.postMessage({ type: "reset" });
  if (cam.scanning) {
    setStatus("status_scanning");
    el.stop.focus({ preventScroll: true });       // the sheet was opened by the camera, not by a button
  } else if (!el.status.dataset.tone || el.status.dataset.tone === "ok") {
    setStatus("status_idle");
  }
});

// ---------------------------------------------------------------- history and settings
function remember(text) {
  loadSettings();
  if (!settings.history) return;
  const safe = forHistory(text);                  // a Wi-Fi password is not kept, one-time-password secrets not at all
  if (!safe) return;
  loadHistory();
  const t = safe.length > TEXT_MAX ? safe.slice(0, TEXT_MAX) : safe;
  history = history.filter((x) => x && x.t !== t);
  history.unshift({ t, ts: Date.now() });
  if (history.length > HISTORY_MAX) history.length = HISTORY_MAX;
  store.set("fqr.history", history);
}

function renderHistory() {
  el.hisList.replaceChildren();
  const fmt = new Intl.DateTimeFormat(document.documentElement.lang, { dateStyle: "medium", timeStyle: "short" });
  for (const item of history) {
    if (!item || typeof item.t !== "string") continue;
    const li = document.createElement("li"), b = document.createElement("button");
    const t = document.createElement("span"), s = document.createElement("span");
    b.type = "button"; t.className = "t"; s.className = "s";
    t.textContent = item.t.replace(/\s+/g, " ").slice(0, 200);
    s.textContent = (T["kind_" + classify(item.t).kind] || "") + " · " + fmt.format(new Date(item.ts || 0));
    b.append(t, s);
    b.addEventListener("click", () => { closeDialog(el.dlgHistory); showResults([{ text: item.t }], 0); });
    li.append(b);
    el.hisList.append(li);
  }
  el.hisEmpty.hidden = history.length > 0;
  el.hisClear.hidden = history.length === 0;
}

el.history.addEventListener("click", () => { loadHistory(); renderHistory(); openDialog(el.dlgHistory); });
el.hisClear.addEventListener("click", () => { history = []; store.set("fqr.history", history); renderHistory(); });
el.settings.addEventListener("click", () => openDialog(el.dlgSettings));
for (const [box, key] of [[el.setContinuous, "continuous"], [el.setVibrate, "vibrate"], [el.setHistory, "history"], [el.setHires, "hd"]]) {
  box.checked = !!settings[key];
  box.addEventListener("change", () => {
    loadSettings();                               // keep what another tab changed
    settings[key] = box.checked;
    store.set("fqr.settings", settings);
    if (key === "history" && !box.checked) { history = []; store.set("fqr.history", history); }
    if (key === "hd" && cam.scanning) { stopCamera(true); startCamera(); }
  });
}
window.addEventListener("storage", (e) => {
  if (e.key !== null && e.key !== "fqr.settings" && e.key !== "fqr.history") return;
  loadSettings();
  loadHistory();
  el.setContinuous.checked = settings.continuous; el.setVibrate.checked = settings.vibrate; el.setHistory.checked = settings.history; el.setHires.checked = settings.hd;
  if (el.dlgHistory.open) renderHistory();
});

// ---------------------------------------------------------------- controls
el.start.addEventListener("click", startCamera);
el.stop.addEventListener("click", () => stopCamera());
for (const b of [el.image, el.image2]) b.addEventListener("click", () => el.file.click());
el.file.addEventListener("change", () => {
  const f = el.file.files && el.file.files[0];
  el.file.value = "";
  if (f) scanImage(f);
});
el.torch.addEventListener("click", async () => {
  if (!cam.track) return;
  const on = el.torch.getAttribute("aria-pressed") !== "true";
  try {
    await cam.track.applyConstraints({ advanced: [{ torch: on }] });
    el.torch.setAttribute("aria-pressed", String(on));
  } catch (e) { /* the device refused: leave the button as it is */ }
});
el.flip.addEventListener("click", async () => {
  // Go through all cameras of the device (phones list their wide, tele and macro lenses separately),
  // not only front and back.
  let list = [];
  try { list = (await navigator.mediaDevices.enumerateDevices()).filter((d) => d.kind === "videoinput" && d.deviceId); } catch (e) { /* below */ }
  const cur = cam.track && cam.track.getSettings ? cam.track.getSettings().deviceId : "";
  if (list.length > 1) {
    const next = list[(list.findIndex((d) => d.deviceId === cur) + 1) % list.length];
    cam.deviceId = next.deviceId;
    if (next.label) toast(next.label);
  } else {
    cam.deviceId = "";
    cam.facing = cam.facing === "environment" ? "user" : "environment";
  }
  stopCamera(true);
  await new Promise((r) => setTimeout(r, 150));       // phones need a moment to release the sensor
  await startCamera();
});
// A photo at the full resolution of the sensor (far more pixels than the video), searched like an image file.
el.shot.addEventListener("click", async () => {
  if (!cam.track || cam.shooting) return;
  cam.shooting = true;
  try {
    const blob = await new window.ImageCapture(cam.track).takePhoto();
    await scanImage(blob);
  } catch (e) {
    setStatus("err_image", "error");
  } finally {
    cam.shooting = false;
  }
});
// Tap on the picture: focus (and expose) there, then go back to continuous focus.
let focusTimer = 0;
el.stage.addEventListener("click", (e) => {
  const caps = cam.caps || {}, track = cam.track;
  if (!cam.scanning || !track || !Array.isArray(caps.focusMode) || e.target.closest("button, input, label, a")) return;
  const r = el.video.getBoundingClientRect(), vw = el.video.videoWidth, vh = el.video.videoHeight;
  if (!vw || !vh || !r.width) return;
  const s = Math.max(r.width / vw, r.height / vh);            // object-fit: cover
  const x = Math.min(1, Math.max(0, ((e.clientX - r.left) - (r.width - vw * s) / 2) / (vw * s)));
  const y = Math.min(1, Math.max(0, ((e.clientY - r.top) - (r.height - vh * s) / 2) / (vh * s)));
  const mode = caps.focusMode.includes("single-shot") ? "single-shot" : caps.focusMode.includes("continuous") ? "continuous" : "";
  if (!mode) return;
  track.applyConstraints({ advanced: [{ pointsOfInterest: [{ x, y }], focusMode: mode }] }).catch(() => {});
  clearTimeout(focusTimer);
  if (mode === "single-shot" && caps.focusMode.includes("continuous")) {
    focusTimer = setTimeout(() => { if (cam.track === track) track.applyConstraints({ advanced: [{ focusMode: "continuous" }] }).catch(() => {}); }, 4000);
  }
});
// Pinch on the picture: zoom (the same camera zoom as the slider).
const pinch = { pts: new Map(), dist: 0, zoom: 1 };
const spread = () => { const [a, b] = [...pinch.pts.values()]; return Math.hypot(a.x - b.x, a.y - b.y); };
el.stage.addEventListener("pointerdown", (e) => {
  if (!cam.scanning || el.zoomWrap.hidden || e.pointerType !== "touch" || e.target.closest("button, input, label, a")) return;
  pinch.pts.set(e.pointerId, { x: e.clientX, y: e.clientY });
  if (pinch.pts.size === 2) { pinch.dist = spread(); pinch.zoom = Number(el.zoom.value); }
});
el.stage.addEventListener("pointermove", (e) => {
  if (!pinch.pts.has(e.pointerId)) return;
  pinch.pts.set(e.pointerId, { x: e.clientX, y: e.clientY });
  if (pinch.pts.size !== 2 || !pinch.dist) return;
  const z = Math.min(Number(el.zoom.max), Math.max(Number(el.zoom.min), pinch.zoom * spread() / pinch.dist));
  el.zoom.value = String(z);
  el.zoom.dispatchEvent(new Event("input"));
});
for (const type of ["pointerup", "pointercancel"]) el.stage.addEventListener(type, (e) => { pinch.pts.delete(e.pointerId); pinch.dist = 0; });

el.zoom.addEventListener("input", () => {
  const z = Number(el.zoom.value);
  el.zoomOut.textContent = z.toFixed(1) + "×";
  cam.zoomNext = z;
  applyZoom();
});

// drop and paste an image
el.stage.addEventListener("dragover", (e) => { e.preventDefault(); el.stage.classList.add("drag"); });
el.stage.addEventListener("dragleave", () => el.stage.classList.remove("drag"));
el.stage.addEventListener("drop", (e) => {
  e.preventDefault();
  el.stage.classList.remove("drag");
  const f = e.dataTransfer && [...e.dataTransfer.files].find((x) => x.type.startsWith("image/"));
  if (f) scanImage(f);
});
document.addEventListener("paste", (e) => {
  const items = (e.clipboardData && e.clipboardData.items) || [];
  for (const it of items) {
    if (it.kind === "file" && it.type.startsWith("image/")) {
      const f = it.getAsFile();
      if (f) { e.preventDefault(); scanImage(f); }
      return;
    }
  }
});

document.addEventListener("keydown", (e) => {
  if (e.key === "Escape" && cam.scanning && !document.querySelector("dialog[open]") && !el.langMenu.open) stopCamera();
});

// the camera is released while the page is in the background
document.addEventListener("visibilitychange", () => {
  if (document.hidden) {
    if (cam.scanning || cam.starting) stopCamera(true);
  } else if (cam.wanted && !cam.scanning) {
    startCamera();
  }
});
window.addEventListener("pagehide", () => stopCamera(true));

// ---------------------------------------------------------------- install and offline
let installEvent = null;
window.addEventListener("beforeinstallprompt", (e) => {
  e.preventDefault();
  installEvent = e;
  el.install.hidden = false;
});
el.install.addEventListener("click", async () => {
  if (!installEvent) return;
  el.install.hidden = true;
  installEvent.prompt();
  try { await installEvent.userChoice; } catch (e) { /* dismissed */ }
  installEvent = null;
});
window.addEventListener("appinstalled", () => { el.install.hidden = true; });

if ("serviceWorker" in navigator && window.isSecureContext) {
  window.addEventListener("load", async () => {
    try {
      // A page that was already controlled is reloaded when a new version takes over
      // (the person asked for the update). The first visit is not: there the worker
      // only starts to control the page, which must not interrupt anything.
      let controlled = !!navigator.serviceWorker.controller, reloading = false, asked = false;
      const reload = () => { if (!reloading) { reloading = true; location.reload(); } };
      navigator.serviceWorker.addEventListener("controllerchange", () => {
        if (!controlled) { controlled = true; return; }
        // The update was asked for here, or nothing is going on: reload. Otherwise (it was started
        // in another tab while this one is scanning or showing a result) offer the reload.
        if (asked || !(cam.scanning || cam.starting || document.querySelector("dialog[open]"))) reload();
        else toast(T.update_available, { label: T.reload, run: reload });
      });
      const reg = await navigator.serviceWorker.register(BASE + "sw.js", { scope: BASE });
      const offerUpdate = (sw) => toast(T.update_available, { label: T.reload, run: () => { asked = true; sw.postMessage({ type: "SKIP_WAITING" }); } });
      if (reg.waiting && navigator.serviceWorker.controller) offerUpdate(reg.waiting);
      reg.addEventListener("updatefound", () => {
        const sw = reg.installing;
        if (!sw) return;
        sw.addEventListener("statechange", () => {
          if (sw.state !== "installed") return;
          if (navigator.serviceWorker.controller) offerUpdate(sw);
        });
      });
    } catch (e) { /* offline support is optional */ }
  });
}

setStatus("status_idle");
