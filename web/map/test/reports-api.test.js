// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-api.test.js - PUT /api/reports/<slug> (src/reports.js) against a real node:sqlite store and the badge service's Bearer auth.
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

/** A badge service and a report store; account 7 signed in 40 days ago, account 8 yesterday. */
function setup() {
  const svc = new BadgeService(new MemoryBadgeBackend(), env, { fetchFn: async () => new Response("", { status: 404 }), now: () => NOW });
  const sql = new Sql();
  const store = new ReportStore(sql);
  noteAccount(sql, 7, "alice", NOW - 40 * DAY, NOW);
  noteAccount(sql, 8, "newbie", NOW - 1 * DAY, NOW);
  return { svc, store };
}

/** Sends PUT /api/reports/<slug> through handleReports; returns { status, body }. */
async function put(deps, slug, { auth, body, raw } = {}) {
  const headers = { "content-type": "application/json" };
  if (auth) headers.Authorization = "Bearer " + auth;
  const req = new Request(`${ORIGIN}/api/reports/${slug}`, { method: "PUT", headers, body: raw ?? JSON.stringify(body ?? { verdict: "works" }) });
  const res = await handleReports(req, new URL(req.url), { ...deps, nowMs: NOW });
  return { status: res.status, body: await res.json() };
}

test("PUT with a bad slug is 400 even when signed in", async () => {
  const { svc, store } = setup();
  const r = await put({ svc, store }, "no-such-mode", { auth: appToken(7, "alice") });
  assert.equal(r.status, 400);
});

test("PUT with a bad field is 400", async () => {
  const { svc, store } = setup();
  const r = await put({ svc, store }, "acars", { auth: appToken(7, "alice"), body: { verdict: "maybe" } });
  assert.equal(r.status, 400);
});

test("PUT without a session is 401", async () => {
  const { svc, store } = setup();
  const r = await put({ svc, store }, "acars");
  assert.equal(r.status, 401);
});

test("PUT with a Bearer token saves the report and returns the mode counts", async () => {
  const { svc, store } = setup();
  const r = await put({ svc, store }, "acars", { auth: appToken(7, "alice"), body: { verdict: "works", radio: "HackRF", sample_rate: 2000000 } });
  assert.equal(r.status, 200);
  assert.equal(r.body.ok, true);
  assert.equal(r.body.created, true);
  assert.deepEqual(r.body.counts, { works: 1, fails: 0, accounts: 1, pending: 0 });
  const again = await put({ svc, store }, "acars", { auth: appToken(7, "alice"), body: { verdict: "fails" } });
  assert.equal(again.body.created, false, "a second write updates the same row");
  assert.deepEqual(again.body.counts, { works: 0, fails: 1, accounts: 1, pending: 0 });
});

test("PUT from an account younger than 30 days is 403 account too new", async () => {
  const { svc, store } = setup();
  const r = await put({ svc, store }, "acars", { auth: appToken(8, "newbie") });
  assert.equal(r.status, 403);
  assert.equal(r.body.error, "account too new");
});
