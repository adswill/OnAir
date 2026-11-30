// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The page's own CSP (public/_headers: script-src 'self'; style-src 'self') blocks inline handlers, inline scripts and style attributes.
import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync, readdirSync } from "node:fs";

const dir = new URL("../public/", import.meta.url);
const pages = readdirSync(dir).filter((f) => f.endsWith(".html"));

test("no inline event handlers, inline scripts or style attributes in public/*.html", () => {
  assert.ok(pages.length > 0);
  for (const f of pages) {
    const html = readFileSync(new URL(f, dir), "utf8");
    assert.doesNotMatch(html, /<[^>]*\son[a-z]+\s*=/i, f + ": inline event handler");
    assert.doesNotMatch(html, /<script(?![^>]*\ssrc=)[^>]*>/i, f + ": inline script");
    assert.doesNotMatch(html, /<[^>]*\sstyle\s*=/i, f + ": style attribute");
    assert.doesNotMatch(html, /javascript:/i, f + ": javascript: URL");
  }
});
test("the search form is kept from submitting by a listener in app.js", () => {
  const js = readFileSync(new URL("app.js", dir), "utf8");
  assert.match(js, /getElementById\("tools"\)\.addEventListener\("submit"/);
});
