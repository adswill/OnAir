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
