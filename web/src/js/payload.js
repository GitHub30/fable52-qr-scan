// What a decoded QR payload is, and what may safely be done with it.
// Nothing here ever executes or navigates: the caller shows the result and the
// person decides. Only the schemes listed below can be opened at all.

const OPEN_SCHEMES = new Set(["http:", "https:"]);
const NEVER_SCHEMES = new Set(["javascript:", "data:", "vbscript:", "file:", "blob:", "about:", "intent:", "view-source:"]);

function unescapeField(s) {
  return s.replace(/\\([\\;,:"])/g, "$1");
}

// "KEY:value;KEY:value;;" with backslash escapes (WIFI:, MECARD:, MATMSG:)
function splitFields(body) {
  const out = {};
  let key = "", val = "", inKey = true;
  for (let i = 0; i < body.length; i++) {
    const c = body[i];
    if (c === "\\" && i + 1 < body.length) { (inKey ? (key += body[i + 1]) : (val += c + body[i + 1])); i++; continue; }
    if (inKey && c === ":") { inKey = false; continue; }
    if (c === ";") {
      if (key && !(key in out)) out[key.toUpperCase()] = unescapeField(val);
      key = ""; val = ""; inKey = true;
      continue;
    }
    if (inKey) key += c; else val += c;
  }
  if (key && !inKey && !(key.toUpperCase() in out)) out[key.toUpperCase()] = unescapeField(val);
  return out;
}

function vcardFields(text) {
  const get = (re) => { const m = text.match(re); return m ? m[1].trim() : ""; };
  const name = get(/^FN[^:\n]*:(.*)$/mi) || get(/^N[^:\n]*:(.*)$/mi).replace(/;+/g, " ").trim();
  return {
    name,
    org: get(/^ORG[^:\n]*:(.*)$/mi).replace(/;+/g, " ").trim(),
    tel: get(/^TEL[^:\n]*:(.*)$/mi),
    email: get(/^EMAIL[^:\n]*:(.*)$/mi),
    url: get(/^URL[^:\n]*:(.*)$/mi),
  };
}

// A plain phone number: digits with the usual separators. Anything else (service codes with * and #,
// pauses, words) is shown but not offered for dialling, so that what is dialled is what is shown.
function plainNumber(num) {
  const t = num.trim();
  if (!/^\+?[\d\s().-]{1,40}$/.test(t)) return "";
  const n = t.replace(/[^\d+]/g, "");
  return /^\+?\d{2,20}$/.test(n) ? n : "";
}

function telHref(num) {
  const n = plainNumber(num);
  return n ? "tel:" + n : "";
}

/**
 * @param {string} text decoded payload
 * @returns {{kind:string, fields:Array<[string,string]>, href:string, host:string, blocked:boolean, secret:string}}
 *   kind: url | wifi | email | tel | sms | geo | contact | event | text
 *   fields: label key (see i18n) and value pairs to show above the raw text
 *   href: link that the "open" button may use ("" if none), host: its host name for http(s)
 *   blocked: the payload is a link of a kind that is deliberately not opened
 *   secret: a value with its own copy button (Wi-Fi password)
 */
export function classify(text) {
  const res = { kind: "text", fields: [], href: "", host: "", blocked: false, secret: "" };
  const t = text.trim();
  if (!t) return res;
  const upper = t.slice(0, 16).toUpperCase();

  if (upper.startsWith("WIFI:")) {
    const f = splitFields(t.slice(5));
    res.kind = "wifi";
    if (f.S !== undefined) res.fields.push(["wifi_ssid", f.S]);
    if (f.P) { res.fields.push(["wifi_password", f.P]); res.secret = f.P; }
    if (f.T) res.fields.push(["wifi_security", f.T]);
    return res;
  }
  if (upper.startsWith("BEGIN:VCARD") || upper.startsWith("MECARD:")) {
    res.kind = "contact";
    let v;
    if (upper.startsWith("MECARD:")) {
      const f = splitFields(t.slice(7));
      v = { name: (f.N || "").replace(/,/g, " "), org: f.ORG || "", tel: f.TEL || "", email: f.EMAIL || "", url: f.URL || "" };
    } else {
      v = vcardFields(t);
    }
    for (const k of ["name", "org", "tel", "email", "url"]) if (v[k]) res.fields.push(["c_" + k, v[k]]);
    return res;
  }
  if (upper.startsWith("BEGIN:VEVENT") || upper.startsWith("BEGIN:VCALENDAR")) {
    res.kind = "event";
    const get = (re) => { const m = t.match(re); return m ? m[1].trim() : ""; };
    for (const [k, re] of [["e_summary", /^SUMMARY[^:\n]*:(.*)$/mi], ["e_start", /^DTSTART[^:\n]*:(.*)$/mi],
      ["e_end", /^DTEND[^:\n]*:(.*)$/mi], ["e_location", /^LOCATION[^:\n]*:(.*)$/mi]]) {
      const v = get(re);
      if (v) res.fields.push([k, v]);
    }
    return res;
  }
  if (upper.startsWith("MATMSG:")) {
    const f = splitFields(t.slice(7));
    res.kind = "email";
    if (f.TO) res.fields.push(["m_to", f.TO]);
    if (f.SUB) res.fields.push(["m_subject", f.SUB]);
    if (f.BODY) res.fields.push(["m_body", f.BODY]);
    if (f.TO && /^[^\s@<>"]+@[^\s@<>"]+$/.test(f.TO)) {
      res.href = "mailto:" + encodeURIComponent(f.TO).replace(/%40/g, "@") +
        "?subject=" + encodeURIComponent(f.SUB || "") + "&body=" + encodeURIComponent(f.BODY || "");
    }
    return res;
  }
  if (/^(smsto|sms):/i.test(t)) {
    const m = t.match(/^(?:smsto|sms):([^:?]*)(?:[:?](?:body=)?([\s\S]*))?$/i);
    res.kind = "sms";
    const num = m ? m[1] : "", body = m && m[2] ? m[2] : "";
    if (num) res.fields.push(["m_to", num]);
    if (body) res.fields.push(["m_body", body]);
    const n = plainNumber(num);
    if (n) res.href = "sms:" + n + (body ? "?body=" + encodeURIComponent(body) : "");
    return res;
  }
  if (/^tel:/i.test(t)) {
    res.kind = "tel";
    const num = t.slice(4);
    res.fields.push(["kind_tel", num]);
    res.href = telHref(num);
    return res;
  }
  if (/^geo:/i.test(t)) {
    const m = t.match(/^geo:(-?\d{1,2}(?:\.\d+)?),(-?\d{1,3}(?:\.\d+)?)/i);
    res.kind = "geo";
    if (m && Math.abs(+m[1]) <= 90 && Math.abs(+m[2]) <= 180) {
      res.fields.push(["g_lat", m[1]], ["g_lng", m[2]]);
      res.href = "geo:" + m[1] + "," + m[2];
    }
    return res;
  }
  if (/^mailto:/i.test(t)) {
    res.kind = "email";
    let u = null;
    try { u = new URL(t); } catch (e) { /* shown as text */ }
    if (u) {
      let to = "";
      try { to = decodeURIComponent(u.pathname); } catch (e) { to = u.pathname; }
      if (to) res.fields.push(["m_to", to]);
      const sub = u.searchParams.get("subject"), body = u.searchParams.get("body");
      if (sub) res.fields.push(["m_subject", sub]);
      if (body) res.fields.push(["m_body", body]);
      // the link is built again from the fields that are shown (no hidden to=, cc= or bcc=)
      if (/^[^\s@<>",;?&]+@[^\s@<>",;?&]+$/.test(to)) {
        const q = [sub ? "subject=" + encodeURIComponent(sub) : "", body ? "body=" + encodeURIComponent(body) : ""].filter(Boolean).join("&");
        res.href = "mailto:" + encodeURIComponent(to).replace(/%40/g, "@") + (q ? "?" + q : "");
      }
    }
    return res;
  }

  // Links. An http(s) link must parse as an absolute URL without whitespace or control characters.
  let candidate = t;
  if (/^www\.[^\s/]+\.[a-z]{2,}(?:[/?#]\S*)?$/i.test(t)) candidate = "https://" + t;
  const scheme = /^([a-z][a-z0-9+.-]*):/i.exec(candidate);
  if (scheme) {
    const proto = scheme[1].toLowerCase() + ":";
    if (OPEN_SCHEMES.has(proto) && !/[\s\u0000-\u001f\u007f]/.test(candidate)) {
      let u = null;
      try { u = new URL(candidate); } catch (e) { /* not a URL */ }
      if (u && OPEN_SCHEMES.has(u.protocol) && u.hostname && !u.username && !u.password) {
        res.kind = "url";
        res.href = u.href;
        res.host = u.hostname;       // ASCII (punycode) form: look-alike characters stay visible as xn--
        return res;
      }
      res.blocked = true;            // malformed, or "https://bank.example@evil.example/" style user info
      return res;
    }
    // script and data links, local files and app deep links are shown, never opened
    if (NEVER_SCHEMES.has(proto) || candidate.slice(scheme[0].length, scheme[0].length + 2) === "//") res.blocked = true;
  }
  return res;
}

/**
 * The text as it is kept in the scan history (which is stored unencrypted in the browser):
 * a Wi-Fi password is left out, and a one-time-password secret is not kept at all ("" is returned).
 */
export function forHistory(text) {
  if (/^\s*otpauth(-migration)?:/i.test(text)) return "";
  const m = /^\s*WIFI:/i.exec(text);
  if (!m) return text;
  // fields end at an unescaped ";" (the last one may be unterminated); the field with the key P goes
  let out = m[0], field = "";
  const flush = (end) => { if (!/^\s*P:/i.test(field)) out += field + end; field = ""; };
  for (let i = m[0].length; i < text.length; i++) {
    const c = text[i];
    if (c === "\\" && i + 1 < text.length) { field += c + text[++i]; continue; }
    if (c === ";") flush(";"); else field += c;
  }
  flush("");
  return out;
}
