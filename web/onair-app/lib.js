// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

/* OnAir Web 3.9: the page's pure code (no DOM), so it runs in node for the tests (tests/web/app.test.js).
 * Frequencies, the spectrum frame, the audio frame, mode search, the panel model built from a schema and a panel object, settings. */
(function (root, factory) {
  const lib = factory();
  if (typeof module === "object" && module.exports) module.exports = lib;
  else root.OnAirLib = lib;
})(typeof globalThis !== "undefined" ? globalThis : this, function () {
  "use strict";

  // ---- frequencies
  function formatMhz(hz) {
    if (!isFinite(hz)) return "---.------";
    const mhz = hz / 1e6;
    let s = mhz.toFixed(6);
    if (mhz >= 1000) s = mhz.toFixed(4);
    return s;
  }
  // "100.5", "100,5", "100.5 MHz", "145800 kHz", "7074000", "7.074M", "1090m" -> Hz, or NaN
  function parseFreq(text) {
    if (typeof text !== "string") return NaN;
    let t = text.trim().toLowerCase().replace(/,/g, ".").replace(/\s+/g, "");
    if (!t) return NaN;
    let mul = 1e6;
    const m = /^([0-9]*\.?[0-9]+)(ghz|g|mhz|m|khz|k|hz)?$/.exec(t);
    if (!m) return NaN;
    const u = m[2] || "";
    if (u === "ghz" || u === "g") mul = 1e9;
    else if (u === "khz" || u === "k") mul = 1e3;
    else if (u === "hz") mul = 1;
    else if (u === "") {
      const v = parseFloat(m[1]);
      mul = v >= 1e5 ? 1 : v >= 1e4 ? 1e3 : 1e6;   // a bare number: Hz when huge, kHz when 5 digits, else MHz
    }
    const hz = Math.round(parseFloat(m[1]) * mul);
    return hz >= 0 && hz <= 1e12 ? hz : NaN;
  }
  // a tuning step that suits the span (one keyboard arrow)
  function tuneStep(spanHz) {
    if (spanHz >= 5e6) return 25e3;
    if (spanHz >= 1e6) return 5e3;
    if (spanHz >= 2e5) return 1e3;
    return 100;
  }

  // ---- the binary frames of the WebSocket
  // spectrum: [1][seq u32][centre f32][rate f32][floor f32][top f32][u8 bins...]
  function decodeSpectrum(buf) {
    const d = new DataView(buf);
    if (buf.byteLength < 21 || d.getUint8(0) !== 1) return null;
    const seq = d.getUint32(1, true), centre = d.getFloat32(5, true), rate = d.getFloat32(9, true), lo = d.getFloat32(13, true), hi = d.getFloat32(17, true);
    const n = buf.byteLength - 21;
    const db = new Float32Array(n);
    const u8 = new Uint8Array(buf, 21, n);
    for (let i = 0; i < n; i++) db[i] = lo + u8[i] / 255 * (hi - lo);
    return { seq, centreHz: centre, rateHz: rate, floorDb: lo, topDb: hi, db, u8 };
  }
  // audio: [2][rate u32][pcm16le mono...]
  function decodeAudio(buf) {
    const d = new DataView(buf);
    if (buf.byteLength < 5 || d.getUint8(0) !== 2) return null;
    const rate = d.getUint32(1, true);
    const n = (buf.byteLength - 5) >> 1;
    const f = new Float32Array(n);
    for (let i = 0; i < n; i++) f[i] = d.getInt16(5 + 2 * i, true) / 32768;
    return { rate, samples: f };
  }
  // x (0..1 across the canvas) <-> Hz for a frame
  function xToHz(x, centreHz, rateHz) { return centreHz + (x - 0.5) * rateHz; }
  function hzToX(hz, centreHz, rateHz) { return rateHz > 0 ? (hz - centreHz) / rateHz + 0.5 : 0.5; }

  // ---- levels and colours straight from the 8-bit bins
  // The frac quantile (the noise floor for 0.1) and the maximum of a frame, in dB, from a 256-entry histogram of its bins instead of a sort
  // of the dB values. The quantile is the value at sorted index floor(n * frac), as a sort would give it.
  function binLevels(u8, frac, floorDb, topDb) {
    const n = u8.length, hist = new Uint32Array(256);
    if (!n) return { lowDb: floorDb, highDb: floorDb };
    let top = 0;
    for (let i = 0; i < n; i++) { const v = u8[i | 0]; hist[v | 0]++; if (v > top) top = v; }   // | 0: integer indices into the typed arrays
    const k = Math.min(n - 1, Math.floor(n * frac));
    let q = 0, seen = hist[0];
    while (seen <= k && q < 255) seen += hist[++q];
    const db = (u) => floorDb + u / 255 * (topDb - floorDb);
    return { lowDb: db(q), highDb: db(top) };
  }
  // One colour per 8-bit bin value for a row: bin -> dB with the row's own floor and top -> index into the 256-colour palette pal
  // (RGB triples) for the display range minDb..maxDb. out (optional, 1024 bytes) receives RGBA.
  function colourTable(pal, floorDb, topDb, minDb, maxDb, out) {
    const t = out || new Uint8ClampedArray(1024), span = maxDb - minDb, step = (topDb - floorDb) / 255;
    for (let i = 0; i < 256; i++) {
      const u = span > 0 ? Math.max(0, Math.min(255, Math.round((floorDb + i * step - minDb) / span * 255))) : 0;
      t[4 * i] = pal[3 * u]; t[4 * i + 1] = pal[3 * u + 1]; t[4 * i + 2] = pal[3 * u + 2]; t[4 * i + 3] = 255;
    }
    return t;
  }

  // the bins to ask the server for when the waterfall is widthPx pixels wide: one per pixel, inside the server's 64..4096
  function autoBins(widthPx) {
    const w = Math.round(Number(widthPx));
    return isFinite(w) && w > 0 ? Math.max(64, Math.min(4096, w)) : 1024;
  }

  // ---- the waterfall's row history
  // A fixed-size ring of rows, newest first. A row is {u8, centreHz, rateHz, floorDb, topDb}: the 8-bit bins are scaled to that frame's own
  // floor and top, so a row cannot be drawn again without its header.
  class RowRing {
    constructor(capacity) { this.cap = Math.max(1, capacity | 0); this.rows = new Array(this.cap); this.head = 0; this.count = 0; }
    push(row) { this.head = (this.head + 1) % this.cap; this.rows[this.head] = row; if (this.count < this.cap) this.count++; }
    // age 0 = the newest row
    get(age) { return age >= 0 && age < this.count ? this.rows[(this.head - age + this.cap) % this.cap] : null; }
    clear() { this.rows.fill(undefined); this.count = 0; }
    // a larger capacity keeps the rows already stored (a smaller one is ignored)
    grow(capacity) {
      const cap = capacity | 0;
      if (cap <= this.cap) return;
      const rows = new Array(cap);
      for (let a = 0; a < this.count; a++) rows[this.count - 1 - a] = this.get(a);   // oldest first, so that head ends on the newest
      this.rows = rows; this.cap = cap; this.head = this.count - 1;
    }
  }
  // Map one row onto w pixels of a view (viewCentreHz, viewRateHz) by frequency: out[x] = the strongest 8-bit bin under pixel x, or -1 where
  // the row's own span does not reach the pixel (drawn black). Pixels that cover several bins take the maximum; one bin spans several pixels.
  function rowToPixels(row, viewCentreHz, viewRateHz, w, out) {
    const u8 = row.u8, n = u8.length, res = out || new Int16Array(w);
    if (!n || !(row.rateHz > 0) || !(viewRateHz > 0)) { res.fill(-1); return res; }
    const rowLo = row.centreHz - row.rateHz / 2, viewLo = viewCentreHz - viewRateHz / 2;
    // bins per pixel in one division, so that equal spans with w == n give exactly one bin per pixel (no x - 1 from rounding)
    const k = n / row.rateHz, scale = (viewRateHz * n) / (w * row.rateHz), off = (viewLo - rowLo) * k;
    for (let x = 0; x < w; x++) {
      const a = off + x * scale, b = off + (x + 1) * scale;
      if (b <= 0 || a >= n) { res[x | 0] = -1; continue; }
      const i0 = Math.max(0, Math.floor(a)), i1 = Math.min(n, Math.max(i0 + 1, Math.floor(b)));
      let v = 0;
      for (let i = i0; i < i1; i++) if (u8[i | 0] > v) v = u8[i | 0];
      res[x | 0] = v;
    }
    return res;
  }

  // ---- modes: ranked search over name, blurb, sub id and group
  function modeSearch(modes, groups, query) {
    const q = (query || "").trim().toLowerCase();
    const words = q.split(/\s+/).filter(Boolean);
    const out = [];
    for (const m of modes) {
      const name = (m.name || "").toLowerCase(), blurb = (m.blurb || "").toLowerCase(), sub = (m.sub || "").toLowerCase();
      const grp = (groups[m.group] || "").toLowerCase();
      let score = 0;
      if (!words.length) score = 1;
      for (const w of words) {
        let s = 0;
        if (name === w || sub === w) s = 100;
        else if (name.startsWith(w)) s = 60;
        else if (name.includes(w)) s = 40;
        else if (sub.includes(w)) s = 30;
        else if (grp.includes(w)) s = 15;
        else if (blurb.includes(w)) s = 10;
        if (!s) { score = 0; break; }
        score += s;
      }
      if (score > 0) out.push({ mode: m, score });
    }
    out.sort((a, b) => b.score - a.score || a.mode.name.localeCompare(b.mode.name));
    return out.map(x => x.mode);
  }

  // ---- the panel model: the schema (an array of field descriptors) + the panel's "fields" object -> widgets in display order
  // A widget: {kind, name, label, unit, value, tier ("s" simple / "a" advanced), cols?, map?}
  const SIMPLE_COMMON = ["snrDb", "locked", "state", "cfoHz", "blocksOk", "blocksBad"];
  function buildPanel(schema, fields, common, advanced) {
    const widgets = [];
    const f = fields || {};
    const c = common || {};
    // the common block first: signal, lock, counts
    for (const n of SIMPLE_COMMON) if (c[n] !== undefined && c[n] !== null) widgets.push({ kind: typeof c[n] === "boolean" ? "bool" : typeof c[n] === "number" ? "num" : "text", name: n, label: commonLabel(n), unit: n === "snrDb" ? "dB" : n === "cfoHz" ? "Hz" : "", value: c[n], tier: "s" });
    if (c.quality && typeof c.quality === "object" && c.quality.label) widgets.push({ kind: "text", name: "quality", label: "Signal quality", value: c.quality.label + (isFinite(c.quality.percent) ? " (" + Math.round(c.quality.percent) + " %)" : ""), tier: "s" });
    let own = 0;
    const arr = Array.isArray(schema) ? schema : [];
    for (const d of arr) {
      if (!d || !d.n) continue;
      const v = f[d.n];
      if (v === undefined) continue;
      let kind = d.k || "text";
      if (kind === "num" || kind === "bool" || kind === "text") {
        if (SIMPLE_COMMON.indexOf(d.n) >= 0 || d.n === "seq" || d.n === "dataValid") continue;   // shown from the common block
        if (v === null) continue;
        if (kind === "num" && typeof v !== "number") kind = typeof v === "boolean" ? "bool" : "text";
      }
      const tier = kind === "num" || kind === "bool" || kind === "text" ? (own++ < 10 ? "s" : "a") : "s";
      if (tier === "a" && !advanced) continue;
      const w = { kind, name: d.n, label: d.l || d.n, unit: d.u || "", value: v, tier };
      if (kind === "table") {
        if (!Array.isArray(v) || !v.length) { if (advanced) widgets.push({ kind: "text", name: d.n, label: d.l || d.n, value: "none yet", tier: "a" }); continue; }
        w.cols = tableColumns(v, d.f);
        if (d.map) w.map = d.map;
      }
      if (kind === "obj" && Array.isArray(d.f)) w.f = d.f;
      if (kind === "text" && typeof v === "string" && v.startsWith("data:image/")) w.kind = "image";
      if (kind === "list" && (!Array.isArray(v) || !v.length)) continue;
      if (kind === "lines" && (!Array.isArray(v) || !v.length)) continue;
      if (kind === "const" && (!Array.isArray(v) || v.length < 4)) continue;
      if (kind === "image" && !v) continue;
      if (kind === "obj" && (!v || typeof v !== "object" || !Object.keys(v).length)) continue;
      widgets.push(w);
    }
    return widgets;
  }
  function commonLabel(n) {
    return { snrDb: "Signal-to-noise", locked: "Locked", state: "State", cfoHz: "Carrier offset", blocksOk: "Blocks OK", blocksBad: "Blocks bad" }[n] || n;
  }
  // the columns of a table: the primitive fields of its rows (first row's keys, plus any later row adds), at most 24; the rows' schema
  // (when the server sent one) gives the labels and units
  function tableColumns(rows, rowSchema) {
    const cols = [];
    const seen = {};
    const labels = {};
    if (Array.isArray(rowSchema)) for (const d of rowSchema) if (d && d.n) labels[d.n] = d;
    for (const r of rows.slice(0, 20)) {
      if (!r || typeof r !== "object") continue;
      for (const k in r) {
        const v = r[k];
        if (seen[k] || v === null || typeof v === "object") continue;
        seen[k] = true;
        const d = labels[k];
        cols.push({ name: k, label: d && d.l && d.l.length <= 24 ? d.l + (d.u ? " (" + d.u + ")" : "") : humanize(k) + (d && d.u ? " (" + d.u + ")" : ""), num: typeof v === "number" });
        if (cols.length >= 24) return cols;
      }
    }
    return cols;
  }
  function humanize(name) {
    let s = String(name).replace(/([a-z0-9])([A-Z])/g, "$1 $2").replace(/_/g, " ");
    s = s.charAt(0).toUpperCase() + s.slice(1);
    return s.replace(/\bDb\b/, "dB").replace(/\bHz\b/, "Hz").replace(/\bSnr\b/, "SNR").replace(/\bId\b/, "ID").replace(/\bPct\b/, "%");
  }
  function formatValue(v, unit) {
    if (v === null || v === undefined) return "";
    if (typeof v === "boolean") return v ? "yes" : "no";
    if (typeof v === "number") {
      if (!isFinite(v)) return "-";
      let s;
      if (Number.isInteger(v)) s = Math.abs(v) >= 1e6 ? v.toLocaleString("en-US") : String(v);
      else if (Math.abs(v) >= 1000) s = v.toFixed(1);
      else if (Math.abs(v) >= 10) s = v.toFixed(2);
      else s = v.toFixed(3);
      if (unit === "Hz" && Math.abs(v) >= 1e6) s = (v / 1e6).toFixed(4) + " M";
      else if (unit === "Hz" && Math.abs(v) >= 1e4) s = (v / 1e3).toFixed(2) + " k";
      return s;
    }
    return String(v);
  }

  // ---- settings: group the server's items
  function groupSettings(items, groups) {
    const out = [];
    for (const g of groups) {
      const its = items.filter(i => i.group === g);
      if (its.length) out.push({ group: g, items: its });
    }
    return out;
  }
  // the value a settings input gives back, typed for the API
  function settingValue(kind, raw) {
    if (kind === "bool") return !!raw;
    if (kind === "int") { const n = Number(raw); return Number.isInteger(n) ? n : NaN; }
    return String(raw);
  }

  // ---- waterfall zoom: 1, 2, 4 ... times narrower than the capture, at most so that 64 FFT bins stay (the server says how many it has).
  // The centre of the part shown: the tuned frequency, kept inside the capture; a frequency at the pointer stays under it on a wheel zoom.
  const ZOOM_MAX = 64;
  function zoomStep(zoom, dir) {
    const z = Math.round(Math.log2(Math.max(1, zoom || 1))) + (dir > 0 ? 1 : dir < 0 ? -1 : 0);
    return Math.pow(2, Math.max(0, Math.min(Math.log2(ZOOM_MAX), z)));
  }
  function zoomCentre(captureCentreHz, captureRateHz, zoom, wantHz) {
    if (!(captureRateHz > 0) || !(zoom > 1)) return captureCentreHz;
    const half = captureRateHz / zoom / 2, lo = captureCentreHz - captureRateHz / 2 + half, hi = captureCentreHz + captureRateHz / 2 - half;
    const c = isFinite(wantHz) ? wantHz : captureCentreHz;
    return Math.max(lo, Math.min(hi, c));
  }
  // zooming about the pointer: the new centre that keeps pointerHz at the same place x (0..1) on the screen
  function zoomAbout(pointerHz, x, captureCentreHz, captureRateHz, newZoom) {
    const span = captureRateHz / Math.max(1, newZoom);
    return zoomCentre(captureCentreHz, captureRateHz, newZoom, pointerHz - (x - 0.5) * span);
  }
  // the tuned frequency left the part shown: centre on it again
  function zoomFollow(frameCentreHz, frameRateHz, tuneHz) {
    if (!isFinite(tuneHz) || !(frameRateHz > 0)) return null;
    const x = hzToX(tuneHz, frameCentreHz, frameRateHz);
    return x < 0.05 || x > 0.95 ? tuneHz : null;
  }

  // ---- mode options: the controls of a mode's own setters (GET /app/v1/options; web_options.h). Simple shows the first ones, Advanced all.
  function buildOptions(schema, values, advanced) {
    const out = [];
    for (const o of schema || []) {
      if (!advanced && o.t === "a") continue;
      const v = values && Object.prototype.hasOwnProperty.call(values, o.n) ? values[o.n] : null;
      out.push({ name: o.n, kind: o.k, label: o.l || humanize(o.n.replace(/^set/, "")), help: o.h || "", unit: o.u || "", choices: o.c || [], value: v, tier: o.t || "s" });
    }
    return out;
  }
  // the value an option control gives back: a number for the API, NaN when the text is not one
  function optionValue(kind, raw) {
    if (kind === "bool") return raw ? 1 : 0;
    const n = Number(String(raw).trim());
    if (!isFinite(n) || String(raw).trim() === "") return NaN;
    if (kind === "int" || kind === "choice" || kind === "mask") return Number.isInteger(n) ? n : NaN;
    return n;
  }
  function maskToggle(value, bit, on) { const v = (value | 0); return on ? (v | bit) : (v & ~bit); }

  // ---- the viewer's state of a session: what the page may do (from hello / session)
  function permissions(hello) {
    const h = hello || {};
    return { control: !!h.control, owner: !!h.owner, role: h.role || "none" };
  }

  // ---- the demodulator bar's pure parts: bandwidth presets per mode (kHz), the passband edges on the spectrum, the waterfall's automatic range
  const DEMOD_BANDWIDTHS_KHZ = { am: [6, 8, 10], nfm: [8, 12.5, 16], wfm: [150, 200], usb: [2.4, 2.7, 3], lsb: [2.4, 2.7, 3], cw: [0.25, 0.5, 1] };
  function bandwidthPresets(mode) { const p = Object.prototype.hasOwnProperty.call(DEMOD_BANDWIDTHS_KHZ, mode) ? DEMOD_BANDWIDTHS_KHZ[mode] : null; return p ? p.slice() : []; }
  // a passband edge dragged to edgeHz, the passband centred on centreHz (both absolute Hz): the new width in Hz, kept inside the mode's
  // preset range (smallest to largest preset, kHz -> Hz). Null for a mode without presets.
  function bandwidthFromEdge(mode, edgeHz, centreHz) {
    const p = bandwidthPresets(mode);
    if (!p.length || !isFinite(edgeHz) || !isFinite(centreHz)) return null;
    const lo = Math.min(...p) * 1000, hi = Math.max(...p) * 1000;
    return Math.round(Math.min(hi, Math.max(lo, 2 * Math.abs(edgeHz - centreHz))));
  }
  // the passband edges in pixels: the offsets low/high are from the tune frequency; the spectrum shows spanHz across widthPx, centred on centreHz
  function passbandPx(tuneHz, lowHz, highHz, centreHz, spanHz, widthPx) {
    const x0 = centreHz - spanHz / 2;
    const px = (f) => (f - x0) / spanHz * widthPx;
    const a = px(tuneHz + lowHz), b = px(tuneHz + highHz);
    return { left: Math.min(a, b), right: Math.max(a, b) };
  }
  // the waterfall's colour range (dB) from the recent rows' percentiles; a manual {min, max} overrides it. Null when there is no data.
  function autoRange(rows, manual, loPct = 2, hiPct = 98) {
    if (manual && isFinite(manual.min) && isFinite(manual.max) && manual.max > manual.min) return { min: manual.min, max: manual.max };
    const v = [];
    for (const r of rows || []) for (const x of r || []) if (isFinite(x)) v.push(x);
    if (!v.length) return null;
    v.sort((a, b) => a - b);
    const at = (p) => v[Math.min(v.length - 1, Math.max(0, Math.round(p / 100 * (v.length - 1))))];
    const lo = at(loPct);
    let hi = at(hiPct);
    if (hi - lo < 1) hi = lo + 1;
    return { min: lo, max: hi };
  }

  // the bar's controls -> the viewer socket's messages (null when the value is not one the server takes)
  const BAR_MODES = ["am", "nfm", "wfm", "usb", "lsb", "cw"];
  function barMessage(action, value) {
    if (action === "mode") return BAR_MODES.indexOf(value) >= 0 ? { type: "tune", mode: value } : null;
    if (action === "bandwidth") return isFinite(value) && value >= 50 && value <= 400000 ? { type: "bandwidth", hz: Math.round(value) } : null;
    if (action === "squelch") return isFinite(value) && value >= -150 && value <= 0 ? { type: "rx", squelch_db: value } : null;   // -150 (the bar's "off"): open
    if (action === "agc") return { type: "rx", agc: value ? "slow" : "off" };
    return null;
  }
  return { barMessage, BAR_MODES, bandwidthPresets, bandwidthFromEdge, passbandPx, autoRange, formatMhz, parseFreq, tuneStep, decodeSpectrum, decodeAudio, xToHz, hzToX, RowRing, rowToPixels, binLevels, colourTable, autoBins, modeSearch, buildPanel, tableColumns, humanize, formatValue, groupSettings, settingValue, permissions,
           zoomStep, zoomCentre, zoomAbout, zoomFollow, ZOOM_MAX, buildOptions, optionValue, maskToggle };
});
