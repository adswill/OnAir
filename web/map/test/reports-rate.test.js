// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-rate.test.js - the write limit (checkWrite in src/reports.js) through PUT /api/reports/<slug>.
import test from "node:test";
import assert from "node:assert/strict";
import { createHmac } from "node:crypto";
import { DatabaseSync } from "node:sqlite";
import { BadgeService } from "../src/badge-service.js";
import { MemoryBadgeBackend } from "../src/badge-stats.js";
import { ReportStore, noteAccount } from "../src/reports-store.js";
import { handleReports, checkWrite } from "../src/reports.js";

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
  return { svc, store };
}
async function put(deps, slug, { auth, body } = {}) {
  const headers = { "content-type": "application/json" };
  if (auth) headers.Authorization = "Bearer " + auth;
  const req = new Request(`${ORIGIN}/api/reports/${slug}`, { method: "PUT", headers, body: JSON.stringify(body ?? { verdict: "works" }) });
  const res = await handleReports(req, new URL(req.url), { ...deps, nowMs: NOW });
  return { status: res.status, body: await res.json() };
}

test("the 31st write in an hour is 429, and the 30th was accepted", async () => {
  const { svc, store } = setup();
  const auth = appToken(7, "alice");
  for (let i = 0; i < 30; i++) {
    const r = await put({ svc, store }, "acars", { auth, body: { verdict: i % 2 ? "fails" : "works" } });
    assert.equal(r.status, 200, "write " + (i + 1));
  }
  const over = await put({ svc, store }, "acars", { auth });
  assert.equal(over.status, 429);
});

test("checkWrite: writes in the hour count against 30, and the day total against 200", () => {
  const nowSec = NOW / 1000;
  const counts = { hour: 0, day: 150 };
  const counter = (uid, since) => (since === nowSec - 3600 ? counts.hour : counts.day);
  assert.equal(checkWrite(counter, 7, nowSec), true, "150 in the day, none in the hour");
  counts.day = 200;
  assert.equal(checkWrite(counter, 7, nowSec), false, "the day limit of 200 stops it");
  counts.day = 10;
  counts.hour = 30;
  assert.equal(checkWrite(counter, 7, nowSec), false, "the hour limit of 30 stops it");
});
