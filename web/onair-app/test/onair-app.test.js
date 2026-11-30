// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

const { test } = require("node:test");
const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { Ring } = require("../worklet.js");

const root = join(__dirname, "..");

test("index.html has no inline event handlers, inline scripts or style attributes", () => {
  const html = readFileSync(join(root, "index.html"), "utf8");
  assert.doesNotMatch(html, /<[^>]*\son[a-z]+\s*=/i, "inline event handler");
  assert.doesNotMatch(html, /<script(?![^>]*\ssrc=)[^>]*>/i, "inline script");
  assert.doesNotMatch(html, /<[^>]*\sstyle\s*=/i, "style attribute");
});

test("the jitter buffer stays silent until it has its target, then plays", () => {
  const r = new Ring(16000, 0.1, 0.4);
  r.push(new Float32Array(800).fill(0.5), 16000); // 0.05 s, under the 0.1 s target
  const quiet = new Float32Array(100);
  r.pull(quiet);
  assert.ok(quiet.every((v) => v === 0));
  assert.equal(r.underruns, 0);
  r.push(new Float32Array(3200).fill(0.5), 16000); // now 0.25 s queued
  const out = new Float32Array(16);
  r.pull(out);
  assert.equal(out[0], 0.5);
});

test("the jitter buffer counts an underrun when it runs dry", () => {
  const r = new Ring(16000, 0.1, 0.4);
  r.push(new Float32Array(3200).fill(0.5), 16000); // 0.2 s
  r.pull(new Float32Array(16000)); // one second of output needs more than was queued
  assert.ok(r.underruns >= 1);
});
