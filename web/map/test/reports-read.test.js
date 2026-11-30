// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-read.test.js - the public read routes GET /api/reports/summary and GET /api/reports/mode/<slug> (src/reports.js)
// against a real node:sqlite store. No session is needed; reporter names must never appear in a response.
import test from "node:test";
import assert from "node:assert/strict";
import { DatabaseSync } from "node:sqlite";
import { ReportStore, noteAccount } from "../src/reports-store.js";
import { handleReports } from "../src/reports.js";

const DAY = 24 * 3600 * 1000;
const ORIGIN = "https://map.on-air.dev";
const NOW = Date.UTC(2026, 10, 30, 12);

const cursor = (list) => ({ toArray: () => list });
class Sql {
  constructor() { this.db = new DatabaseSync(":memory:"); }
  exec(query, ...binds) {
    if (binds.length === 0 && !/^\s*(SELECT|PRAGMA)/i.test(query)) { this.db.exec(query); return cursor([]); }
    return cursor(this.db.prepare(query).all(...binds));
  }
}

/** A store with account 7 ("alice", 40 days old, shows her name) and 8 ("newbie", 1 day old), and some reports on acars. */
function setup() {
  const sql = new Sql();
  const store = new ReportStore(sql);
  noteAccount(sql, 7, "alice", NOW - 40 * DAY, NOW);
  noteAccount(sql, 8, "newbie", NOW - 1 * DAY, NOW);
  store.upsert("acars", 7, { verdict: "works", note: "clean decode", showName: true }, 1000);
  store.upsert("acars", 8, { verdict: "fails", note: "too new" }, 2000);
  return { store };
}

async function get(deps, path) {
  const req = new Request(ORIGIN + path, { method: "GET" });
  const res = await handleReports(req, new URL(req.url), { ...deps, nowMs: NOW });
  return { status: res.status, headers: res.headers, text: await res.text() };
}

test("summary carries a 60 second public cache header", async () => {
  const { store } = setup();
  const r = await get({ store }, "/api/reports/summary");
  assert.equal(r.status, 200);
  assert.equal(r.headers.get("Cache-Control"), "public, max-age=60");
});

test("summary for one mode gives its counts; the newbie's report is pending", async () => {
  const { store } = setup();
  const r = await get({ store }, "/api/reports/summary?mode=acars");
  assert.equal(r.status, 200);
  assert.deepEqual(JSON.parse(r.text).modes, { acars: { works: 1, fails: 0, accounts: 1, pending: 1 } });
});

test("summary with no mode lists every mode, reported or not", async () => {
  const { store } = setup();
  const modes = JSON.parse((await get({ store }, "/api/reports/summary")).text).modes;
  assert.equal(modes.acars.works, 1);
  assert.deepEqual(modes["ads-b"], { works: 0, fails: 0, accounts: 0, pending: 0 });
});

test("an unknown mode gives 404 on both read routes", async () => {
  const { store } = setup();
  assert.equal((await get({ store }, "/api/reports/summary?mode=no-such-mode")).status, 404);
  assert.equal((await get({ store }, "/api/reports/mode/no-such-mode")).status, 404);
});

test("mode page gives works, fails and the newest notes, newest first, limited", async () => {
  const { store } = setup();
  store.upsert("acars", 7, { verdict: "works", note: "second" }, 3000);
  const r = await get({ store }, "/api/reports/mode/acars?limit=1");
  assert.equal(r.status, 200);
  const body = JSON.parse(r.text);
  assert.equal(body.works, 1);
  assert.equal(body.fails, 0);
  assert.equal(body.notes.length, 1);
  assert.equal(body.notes[0].note, "second");
});

test("reporter names never appear on the public read routes, even when the account chose to show it", async () => {
  const { store } = setup();
  const summary = (await get({ store }, "/api/reports/summary?mode=acars")).text;
  const page = (await get({ store }, "/api/reports/mode/acars?limit=5")).text;
  assert.ok(!summary.includes("alice") && !summary.includes("newbie"));
  assert.ok(!page.includes("alice") && !page.includes("newbie"));
  assert.ok(page.includes("clean decode"), "the note text itself is still shown");
});
