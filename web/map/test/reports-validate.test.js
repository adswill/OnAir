// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

import test from "node:test";
import assert from "node:assert/strict";
import { validateReport } from "../src/reports-validate.js";

const ok = (extra) => validateReport({ verdict: "works", ...extra });

test("verdict must be works or fails", () => {
  assert.equal(validateReport({ verdict: "works" }).ok, true);
  assert.equal(validateReport({ verdict: "fails" }).ok, true);
  assert.equal(validateReport({ verdict: "maybe" }).ok, false);
  assert.equal(validateReport({}).ok, false);
});
test("radio is trimmed and limited to 40 characters", () => {
  assert.equal(ok({ radio: "  HackRF Pro  " }).value.radio, "HackRF Pro");
  assert.equal(ok({ radio: "x".repeat(40) }).ok, true);
  assert.equal(ok({ radio: "x".repeat(41) }).ok, false);
});
test("sample_rate is an integer from 1000 to 100000000 or null", () => {
  assert.equal(ok({ sample_rate: 2400000 }).value.sample_rate, 2400000);
  assert.equal(ok({}).value.sample_rate, null);
  assert.equal(ok({ sample_rate: 999 }).ok, false);
  assert.equal(ok({ sample_rate: 100000001 }).ok, false);
  assert.equal(ok({ sample_rate: 2.5e6 + 0.5 }).ok, false);
});
test("version is empty or digits.digits[.digits]", () => {
  assert.equal(ok({ version: "3.9" }).value.version, "3.9");
  assert.equal(ok({ version: "3.9.1" }).ok, true);
  assert.equal(ok({ version: "" }).ok, true);
  assert.equal(ok({ version: "v3.9" }).ok, false);
});
test("country is empty or two capital letters", () => {
  assert.equal(ok({ country: "AE" }).value.country, "AE");
  assert.equal(ok({ country: "ae" }).ok, false);
  assert.equal(ok({ country: "USA" }).ok, false);
});
test("note is limited to 280 characters after links are removed", () => {
  assert.equal(ok({ note: "a".repeat(280) }).ok, true);
  assert.equal(ok({ note: "a".repeat(281) }).ok, false);
});
test("a link is stripped from the note", () => {
  const r = ok({ note: "clear audio see https://example.com/x and www.example.org now" });
  assert.equal(r.ok, true);
  assert.equal(r.value.note, "clear audio see and now");
});
test("show_name defaults to false and must be a boolean", () => {
  assert.equal(ok({}).value.show_name, false);
  assert.equal(ok({ show_name: true }).value.show_name, true);
  assert.equal(ok({ show_name: "yes" }).ok, false);
});
test("a body that is not an object is refused", () => {
  assert.equal(validateReport(null).ok, false);
  assert.equal(validateReport([]).ok, false);
});
