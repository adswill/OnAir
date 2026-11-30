// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-store-delete.test.js - deleteAll / deleteMode / mine (src/reports-store.js) on a real node:sqlite database.
import test from "node:test";
import assert from "node:assert/strict";
import { DatabaseSync } from "node:sqlite";
import { ReportStore, noteAccount } from "../src/reports-store.js";

const DAY = 24 * 3600 * 1000;
const NOW = Date.UTC(2026, 10, 30, 12);
const cursor = (list) => ({ toArray: () => list });
class Sql {
  constructor() { this.db = new DatabaseSync(":memory:"); }
  exec(query, ...binds) {
    if (binds.length === 0 && !/^\s*(SELECT|PRAGMA)/i.test(query)) { this.db.exec(query); return cursor([]); }
    return cursor(this.db.prepare(query).all(...binds));
  }
}

function setup() {
  const sql = new Sql();
  const store = new ReportStore(sql);
  noteAccount(sql, 7, "alice", NOW - 40 * DAY, NOW);
  noteAccount(sql, 9, "bob", NOW - 40 * DAY, NOW);
  const row = { verdict: "works", radio: "HackRF" };
  store.upsert("acars", 7, row, 1);
  store.upsert("acars", 9, row, 1);
  store.upsert("ais", 7, { verdict: "fails" }, 1);
  return store;
}

test("deleteAll removes the caller's reports and account row, and keeps the other account's row", () => {
  const store = setup();
  store.deleteAll(7);
  assert.equal(store.mine(7).length, 0);
  assert.equal(store.account(7), null);
  assert.deepEqual(store.counts("acars", NOW), { works: 1, fails: 0, accounts: 1, pending: 0 });
  assert.equal(store.mine(9).length, 1);
});

test("deleteMode removes one report of the caller and reports how many rows went", () => {
  const store = setup();
  assert.equal(store.deleteMode(7, "acars"), 1);
  assert.equal(store.deleteMode(7, "acars"), 0, "nothing left to remove");
  assert.deepEqual(store.mine(7).map((r) => r.mode), ["ais"]);
  assert.equal(store.counts("acars", NOW).works, 1, "bob's report stays");
});

test("mine returns only the caller's own rows", () => {
  const store = setup();
  assert.deepEqual(store.mine(9).map((r) => r.mode), ["acars"]);
});
