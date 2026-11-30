// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-routes.test.js - the hub routes /api/reports/* with the site origin and credentials (src/index.js).
import test from "node:test";
import assert from "node:assert/strict";
import { MapHub } from "../src/index.js";

const SITE = "https://on-air.dev";
function fakeCtx() {
  const cursor = { toArray: () => [], rowsWritten: 0 };
  return {
    storage: { sql: { exec: () => cursor }, transactionSync: (fn) => fn(), setAlarm: () => {} },
    blockConcurrencyWhile: (fn) => fn(),
    getWebSockets: () => [],
  };
}
async function hub() {
  const h = new MapHub(fakeCtx(), { SESSION_SECRET: "hub-test-secret-0123456789" });
  await h.ready;
  return h;
}

test("an OPTIONS preflight on /api/reports/summary names the site origin with credentials, not '*'", async () => {
  const h = await hub();
  const r = await h.fetch(new Request("https://map.on-air.dev/api/reports/summary", { method: "OPTIONS" }));
  assert.equal(r.headers.get("Access-Control-Allow-Origin"), SITE);
  assert.equal(r.headers.get("Access-Control-Allow-Credentials"), "true");
  assert.match(r.headers.get("Access-Control-Allow-Headers"), /X-CSRF-Token/);
});

test("a GET on /api/reports/summary answers from the reports store with the site origin", async () => {
  const h = await hub();
  const r = await h.fetch(new Request("https://map.on-air.dev/api/reports/summary?mode=no-such-mode"));
  assert.equal(r.status, 404);
  assert.equal(r.headers.get("Access-Control-Allow-Origin"), SITE);
});

test("a badge path still answers with '*'", async () => {
  const h = await hub();
  const r = await h.fetch(new Request("https://map.on-air.dev/api/leaderboard", { method: "OPTIONS" }));
  assert.equal(r.headers.get("Access-Control-Allow-Origin"), "*");
});
