// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-store-counts.test.js - ReportStore.counts (accounts older than 30 days count, younger ones are pending) and
// ReportStore.notes (login only when the account shows it). Runs against a memory SQL double that understands only the two queries.
import test from "node:test";
import assert from "node:assert/strict";
import { ReportStore } from "../src/reports-store.js";

const DAY = 24 * 3600 * 1000;
const NOW = 200 * DAY;

class MemSql {
  constructor() { this.reports = []; this.users = new Map(); }
  exec(query, ...binds) {
    const q = query.replace(/\s+/g, " ").trim();
    if (/^CREATE TABLE/i.test(q)) return cursor([]);
    if (/^SELECT r\.verdict AS verdict, \(u\.gh_created/.test(q)) {
      const cutoff = binds[0], modeId = binds[1];
      const groups = new Map();
      for (const r of this.reports.filter((x) => x.mode_id === modeId)) {
        const u = this.users.get(r.uid);
        const aged = u && u.gh_created != null && u.gh_created <= cutoff ? 1 : 0;
        const k = `${r.verdict}\u0000${aged}`;
        groups.set(k, { verdict: r.verdict, aged, n: (groups.get(k)?.n ?? 0) + 1 });
      }
      return cursor([...groups.values()]);
    }
    if (/^SELECT r\.verdict AS verdict, r\.radio AS radio/.test(q)) {
      const modeId = binds[0], limit = binds[1];
      return cursor(this.reports
        .filter((x) => x.mode_id === modeId)
        .sort((a, b) => b.updated_at - a.updated_at)
        .slice(0, limit)
        .map((r) => ({ ...r, login: this.users.get(r.uid)?.login ?? null })));
    }
    throw new Error("unexpected SQL: " + q);
  }
}
const cursor = (list) => ({ toArray: () => list });
const report = (uid, verdict, extra = {}) => ({ mode_id: "dvbt", uid, verdict, radio: "", version: "", country: "", note: "", show_name: 0, updated_at: NOW, ...extra });

test("an account older than 30 days counts, a 2-day-old account is pending", () => {
  const sql = new MemSql();
  sql.reports.push(report(1, "works"), report(2, "fails"));
  sql.users.set(1, { login: "old", gh_created: NOW - 40 * DAY });
  sql.users.set(2, { login: "new", gh_created: NOW - 2 * DAY });
  const c = new ReportStore(sql).counts("dvbt", NOW);
  assert.deepEqual(c, { works: 1, fails: 0, accounts: 1, pending: 1 });
});

test("a report whose account row is unknown is pending, not counted", () => {
  const sql = new MemSql();
  sql.reports.push(report(3, "works"));
  const c = new ReportStore(sql).counts("dvbt", NOW);
  assert.deepEqual(c, { works: 0, fails: 0, accounts: 0, pending: 1 });
});

test("notes show the login only when show_name is set, newest first, capped by limit", () => {
  const sql = new MemSql();
  sql.reports.push(
    report(1, "works", { show_name: 1, radio: "HackRF", updated_at: NOW - 10 }),
    report(2, "fails", { show_name: 0, radio: "RTL", updated_at: NOW }),
  );
  sql.users.set(1, { login: "shown", gh_created: NOW - 40 * DAY });
  sql.users.set(2, { login: "hidden", gh_created: NOW - 40 * DAY });
  const store = new ReportStore(sql);
  const rows = store.notes("dvbt", 10);
  assert.equal(rows.length, 2);
  assert.equal(rows[0].verdict, "fails");
  assert.equal(rows[0].login, null);
  assert.equal(rows[1].login, "shown");
  assert.equal(rows[1].radio, "HackRF");
  assert.equal(store.notes("dvbt", 1).length, 1);
});
