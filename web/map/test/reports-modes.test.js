// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The report mode allow-list in src/reports-modes.js: its size is the mode count when it was generated (406 entries in the
// site's modes.json), each slug is a clean lower-case word, and a known mode name maps to its slug by the site's rule.
import test from "node:test";
import assert from "node:assert/strict";
import { REPORT_SLUGS } from "../src/reports-modes.js";

test("the allow-list holds the 406 mode slugs of the site's mode list", () => {
  assert.equal(REPORT_SLUGS.size, 406);
});

test("every slug is lower-case words joined by single dashes", () => {
  for (const s of REPORT_SLUGS) assert.match(s, /^[a-z0-9]+(-[a-z0-9]+)*$/, s);
});

test("a known mode name slugs into the set: '+' becomes plus, '/' becomes a dash", () => {
  assert.ok(REPORT_SLUGS.has("dab-dabplus"));
  assert.ok(REPORT_SLUGS.has("mode-a-c"));
  assert.ok(REPORT_SLUGS.has("ads-b"));
  assert.equal(REPORT_SLUGS.has("dab-dab-plus"), false);
});
