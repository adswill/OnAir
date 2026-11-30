// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-me.test.js - GET /api/reports/me and DELETE /api/reports/me | <slug> (src/reports.js) for the caller's own rows.
import test from "node:test";
import assert from "node:assert/strict";
import { createHmac } from "node:crypto";
import { DatabaseSync } from "node:sqlite";
import { BadgeService } from "../src/badge-service.js";
import { MemoryBadgeBackend } from "../src/badge-stats.js";
import { ReportStore, noteAccount } from "../src/reports-store.js";
import { handleReports } from "../src/reports.js";

const DAY = 24 * 3600 * 1000;
const SECRET = "test-secret-0123456789abcdef";
const ORIGIN = "https://map.on-air.dev";
const NOW = Date.UTC(2026, 10, 30, 12);
const env = { SESSION_SECRET: SECRET, GITHUB_CLIENT_ID: "Ov23li3cNdYJUxpl572P", GITHUB_CLIENT_SECRET: "cs" };

const cursor = (list) => ({ toArray: () => list });
class Sql {
  constructor() { this.db = new DatabaseSync(":memory:"); }
  exec(query, ...binds) {
    if (binds.length === 0 && !/^\s*(SELECT|PRAGMA)/i.test(query)) { this.db.exec(query); return cursor([]); }
    return cursor(this.db.prepare(query).all(...binds));
  }
}
function marketToken(payload) {
  const p = Buffer.from(JSON.stringify(payload)).toString("base64url");
  return p + "." + createHmac("sha256", SECRET).update(p).digest("base64url");
}
const appToken = (uid, login) => marketToken({ uid, login, iat: Math.floor(NOW / 1000) - 5, exp: Math.floor(NOW / 1000) + 86400 });

function setup() {
  const svc = new BadgeService(new MemoryBadgeBackend(), env, { fetchFn: async () => new Response("", { status: 404 }), now: () => NOW });
  const sql = new Sql();
  const store = new ReportStore(sql);
  noteAccount(sql, 7, "alice", NOW - 40 * DAY, NOW);
  noteAccount(sql, 9, "bob", NOW - 40 * DAY, NOW);
  store.upsert("acars", 7, { verdict: "works" }, 1);
  store.upsert("acars", 9, { verdict: "fails" }, 1);
  store.upsert("ais", 9, { verdict: "works" }, 1);
  return { svc, store };
}
async function call(deps, method, path, auth) {
  const headers = {};
  if (auth) headers.Authorization = "Bearer " + auth;
  const req = new Request(ORIGIN + path, { method, headers });
  const res = await handleReports(req, new URL(req.url), { ...deps, nowMs: NOW });
  return { status: res.status, body: await res.json() };
}

test("GET /api/reports/me without a session is 401", async () => {
  const { svc, store } = setup();
  assert.equal((await call({ svc, store }, "GET", "/api/reports/me")).status, 401);
});

test("GET /api/reports/me returns only the caller's own rows", async () => {
  const { svc, store } = setup();
  const r = await call({ svc, store }, "GET", "/api/reports/me", appToken(9, "bob"));
  assert.equal(r.status, 200);
  assert.deepEqual(r.body.reports.map((x) => x.mode).sort(), ["acars", "ais"]);
});

test("a user cannot delete another user's rows", async () => {
  const { svc, store } = setup();
  const r = await call({ svc, store }, "DELETE", "/api/reports/acars", appToken(9, "bob"));
  assert.equal(r.status, 200);
  assert.equal(r.body.deleted, 1);
  assert.equal(store.counts("acars", NOW).works, 1, "alice's report stays");
  assert.equal(store.mine(7).length, 1);
});

test("DELETE /api/reports/me removes every report of the caller only", async () => {
  const { svc, store } = setup();
  const r = await call({ svc, store }, "DELETE", "/api/reports/me", appToken(9, "bob"));
  assert.equal(r.status, 200);
  assert.equal(store.mine(9).length, 0);
  assert.equal(store.mine(7).length, 1);
});

test("DELETE without a session is 401, and an unknown slug is 400", async () => {
  const { svc, store } = setup();
  assert.equal((await call({ svc, store }, "DELETE", "/api/reports/me")).status, 401);
  assert.equal((await call({ svc, store }, "DELETE", "/api/reports/no-such-mode", appToken(9, "bob"))).status, 400);
});
