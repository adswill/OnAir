// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

const { test } = require("node:test");
const assert = require("node:assert/strict");
const lib = require("../lib.js");

test("bandwidth presets per mode, empty for an unknown mode", () => {
  assert.deepEqual(lib.bandwidthPresets("am"), [6, 8, 10]);
  assert.deepEqual(lib.bandwidthPresets("wfm"), [150, 200]);
  assert.deepEqual(lib.bandwidthPresets("cw"), [0.25, 0.5, 1]);
  assert.deepEqual(lib.bandwidthPresets("toString"), []);
  const copy = lib.bandwidthPresets("am");
  copy.push(99);
  assert.deepEqual(lib.bandwidthPresets("am"), [6, 8, 10]);
});

test("passband edges sit at tune plus the offsets, in pixels, low edge first", () => {
  // 100 kHz span across 1000 px centred on 100 MHz; the tune is 10 kHz above the centre, passband -4 kHz .. +4 kHz
  const p = lib.passbandPx(100e6 + 10e3, -4e3, 4e3, 100e6, 100e3, 1000);
  assert.ok(Math.abs(p.left - 560) < 1e-6);
  assert.ok(Math.abs(p.right - 640) < 1e-6);
});

test("passband edges are ordered when the offsets come reversed", () => {
  const p = lib.passbandPx(0, 3000, -3000, 0, 60000, 600);
  assert.ok(p.left < p.right);
  assert.ok(Math.abs(p.left - 270) < 1e-9);
  assert.ok(Math.abs(p.right - 330) < 1e-9);
});

test("the automatic range takes the 2nd and 98th percentiles of the recent rows", () => {
  const rows = [];
  for (let i = 0; i < 100; i++) rows.push([i]); // levels 0..99
  const r = lib.autoRange(rows);
  assert.equal(r.min, 2);
  assert.equal(r.max, 97);
});

test("a manual range overrides the automatic one, and a flat or empty input is safe", () => {
  assert.deepEqual(lib.autoRange([[1, 2, 3]], { min: -90, max: -20 }), { min: -90, max: -20 });
  assert.deepEqual(lib.autoRange([[5, 5, 5]]), { min: 5, max: 6 });
  assert.equal(lib.autoRange([]), null);
  assert.equal(lib.autoRange([[NaN, undefined]]), null);
});

test("the bar's controls become the viewer socket's messages", () => {
  assert.deepEqual(lib.barMessage("mode", "cw"), { type: "tune", mode: "cw" });
  assert.equal(lib.barMessage("mode", "dsb"), null);            // not a mode the bar offers
  assert.equal(lib.barMessage("mode", "toString"), null);
  assert.deepEqual(lib.barMessage("bandwidth", 2700.4), { type: "bandwidth", hz: 2700 });
  assert.equal(lib.barMessage("bandwidth", 10), null);          // below 50 Hz
  assert.equal(lib.barMessage("bandwidth", 500000), null);      // above 400 kHz
  assert.equal(lib.barMessage("bandwidth", NaN), null);
  assert.deepEqual(lib.barMessage("squelch", -90), { type: "rx", squelch_db: -90 });
  assert.deepEqual(lib.barMessage("squelch", -150), { type: "rx", squelch_db: -150 });   // the bar's off
  assert.equal(lib.barMessage("squelch", 3), null);
  assert.deepEqual(lib.barMessage("agc", true), { type: "rx", agc: "slow" });
  assert.deepEqual(lib.barMessage("agc", false), { type: "rx", agc: "off" });
  assert.equal(lib.barMessage("retune", 1), null);
});

test("the bar offers the six listening modes the server accepts", () => {
  assert.deepEqual(lib.BAR_MODES, ["am", "nfm", "wfm", "usb", "lsb", "cw"]);
});

test("dragging a passband edge gives the width, centred on the passband, clamped to the mode's presets", () => {
  // AM presets 6, 8, 10 kHz: an edge 3 kHz off the centre is a 6 kHz passband
  assert.equal(lib.bandwidthFromEdge("am", 100e6 + 3000, 100e6), 6000);
  // an edge 500 Hz off is 1 kHz wide: clamped up to the smallest preset
  assert.equal(lib.bandwidthFromEdge("am", 100e6 + 500, 100e6), 6000);
  // an edge 20 kHz off is 40 kHz wide: clamped down to the largest preset
  assert.equal(lib.bandwidthFromEdge("am", 100e6 - 20000, 100e6), 10000);
  // the centre is what the edge is measured from, either side gives the same width (USB presets 2.4, 2.7, 3 kHz)
  assert.equal(lib.bandwidthFromEdge("usb", 7.1e6 + 1500 + 1000, 7.1e6 + 1500), 2400);
  assert.equal(lib.bandwidthFromEdge("usb", 7.1e6 + 1500 - 1000, 7.1e6 + 1500), 2400);
  assert.equal(lib.bandwidthFromEdge("usb", 7.1e6 + 1500 + 9000, 7.1e6 + 1500), 3000);
  assert.equal(lib.bandwidthFromEdge("cw", 7.0e6 - 300, 7.0e6), 600);
  assert.equal(lib.bandwidthFromEdge("cw", 7.0e6 - 10, 7.0e6), 250);
});

test("no width for a mode without presets or a non-finite edge", () => {
  assert.equal(lib.bandwidthFromEdge("toString", 1, 0), null);
  assert.equal(lib.bandwidthFromEdge("am", NaN, 0), null);
});
