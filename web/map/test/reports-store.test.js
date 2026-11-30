// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-store.test.js - ReportStore.upsert against a memory SQL double: one row per (mode, account), created_at kept on update.
import test from "node:test";
import assert from "node:assert/strict";
import { ReportStore } from "../src/reports-store.js";

// Understands only the statements ReportStore issues: CREATE TABLE (ignored), the existence SELECT and the INSERT ... ON CONFLICT upsert.
class MemSql {
  constructor() { this.rows = new Map(); }
  exec(query, ...binds) {
    const q = query.replace(/\s+/g, " ").trim();
    if (/^CREATE TABLE/i.test(q)) return cursor([]);
    if (/^SELECT created_at FROM rp_reports WHERE mode_id = \? AND uid = \?$/.test(q)) {
      const r = this.rows.get(key(binds[0], binds[1]));
      return cursor(r ? [{ created_at: r.created_at }] : []);
    }
    const m = q.match(/^INSERT INTO rp_reports \(([^)]*)\) VALUES \([^)]*\) ON CONFLICT\(([^)]*)\) DO UPDATE SET (.*)$/);
    if (m) {
      const cols = m[1].split(",").map((s) => s.trim());
      const rec = {};
      cols.forEach((c, i) => { rec[c] = binds[i]; });
      const k = key(rec.mode_id, rec.uid);
      const old = this.rows.get(k);
      if (!old) { this.rows.set(k, rec); return cursor([]); }
      for (const set of m[3].split(",")) {
        const [col, src] = set.split("=").map((s) => s.trim());
        old[col] = rec[src.replace("excluded.", "")];
      }
      return cursor([]);
    }
    throw new Error("unexpected SQL: " + q);
  }
}
const key = (mode, uid) => `${mode}\u0000${uid}`;
const cursor = (list) => ({ toArray: () => list });

test("first write creates the row, a second write updates it", () => {
  const sql = new MemSql();
  const store = new ReportStore(sql);
  const first = store.upsert("dvbt", 42, { verdict: "works", radio: "HackRF" }, 1000);
  assert.equal(first.created, true);
  const second = store.upsert("dvbt", 42, { verdict: "fails", radio: "RTL" }, 2000);
  assert.equal(second.created, false);
});

test("created_at is kept, updated_at moves, verdict changes, no second row", () => {
  const sql = new MemSql();
  const store = new ReportStore(sql);
  store.upsert("dvbt", 42, { verdict: "works" }, 1000);
  store.upsert("dvbt", 42, { verdict: "fails", sampleRate: 2000000, showName: true }, 2000);
  const row = sql.rows.get(key("dvbt", 42));
  assert.equal(row.created_at, 1000);
  assert.equal(row.updated_at, 2000);
  assert.equal(row.verdict, "fails");
  assert.equal(row.sample_rate, 2000000);
  assert.equal(row.show_name, 1);
  assert.equal(sql.rows.size, 1);
});

test("the same account on another mode, or another account on the same mode, is a new row", () => {
  const sql = new MemSql();
  const store = new ReportStore(sql);
  assert.equal(store.upsert("dvbt", 42, { verdict: "works" }, 1000).created, true);
  assert.equal(store.upsert("dab", 42, { verdict: "works" }, 1000).created, true);
  assert.equal(store.upsert("dvbt", 7, { verdict: "works" }, 1000).created, true);
  assert.equal(sql.rows.size, 3);
});
