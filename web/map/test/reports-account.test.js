// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-account.test.js - the GitHub account row written at sign-in (rp_users: login, gh_created in ms, NULL when unknown) and the
// 30-day check accountOldEnough. Runs on node:sqlite, behind the same exec(query, ...binds).toArray() shape the Durable Object uses.
import test from "node:test";
import assert from "node:assert/strict";
import { DatabaseSync } from "node:sqlite";
import { noteAccount, accountOldEnough } from "../src/reports-store.js";
import { SqlBadgeBackend } from "../src/badge-store.js";
import { BadgeService } from "../src/badge-service.js";

const DAY = 24 * 3600 * 1000;
const NOW = Date.UTC(2026, 10, 30, 12);
const SECRET = "test-secret-0123456789abcdef";
const ORIGIN = "https://map.on-air.dev";

const cursor = (list) => ({ toArray: () => list });
class Sql {
  constructor() { this.db = new DatabaseSync(":memory:"); }
  exec(query, ...binds) {
    if (binds.length === 0 && !/^\s*(SELECT|PRAGMA)/i.test(query)) { this.db.exec(query); return cursor([]); }
    return cursor(this.db.prepare(query).all(...binds));
  }
  account(uid) {
    const r = this.db.prepare("SELECT login, gh_created FROM rp_users WHERE uid = ?").get(uid);
    return r ? { ...r } : null;
  }
}

test("accountOldEnough: 29.9 days is too young, 30 days counts, unknown creation time never counts", () => {
  assert.equal(accountOldEnough({ gh_created: NOW - Math.round(29.9 * DAY) }, NOW), false, "29.9 days");
  assert.equal(accountOldEnough({ gh_created: NOW - 30 * DAY + 1 }, NOW), false, "one ms short of 30 days");
  assert.equal(accountOldEnough({ gh_created: NOW - 30 * DAY }, NOW), true, "exactly 30 days");
  assert.equal(accountOldEnough({ gh_created: NOW - 400 * DAY }, NOW), true, "old account");
  assert.equal(accountOldEnough({ gh_created: null }, NOW), false, "NULL creation time");
  assert.equal(accountOldEnough({}, NOW), false, "no creation time");
  assert.equal(accountOldEnough(null, NOW), false, "no account row");
});

test("noteAccount stores the login and the creation time in ms", () => {
  const sql = new Sql();
  const created = Date.parse("2020-01-02T03:04:05Z");
  noteAccount(sql, 42, "alice", created, NOW);
  assert.deepEqual(sql.account(42), { login: "alice", gh_created: created });
});

test("noteAccount stores NULL when GitHub gave no usable date", () => {
  const sql = new Sql();
  noteAccount(sql, 43, "bob", null, NOW);
  assert.deepEqual(sql.account(43), { login: "bob", gh_created: null });
});

test("a later sign-in updates the login and keeps a date it already had", () => {
  const sql = new Sql();
  const created = Date.parse("2020-01-02T03:04:05Z");
  noteAccount(sql, 42, "alice", created, NOW);
  noteAccount(sql, 42, "alice2", null, NOW + 1000);
  assert.deepEqual(sql.account(42), { login: "alice2", gh_created: created });
});

const call = (svc, method, path, { headers = {} } = {}) => {
  const req = new Request(ORIGIN + path, { method, headers });
  return svc.handle(req, new URL(req.url));
};

/** A BadgeService on the real SQL backend, with a scripted GitHub that returns the given user for each code. */
function service(sql, users) {
  const gh = async (url, init) => {
    if (url.endsWith("/access_token")) {
      const code = JSON.parse(init.body).code;
      return users[code] ? Response.json({ access_token: "ghu_" + code }) : Response.json({ error: "bad_verification_code" });
    }
    if (url.endsWith("/user")) return Response.json(users[init.headers.authorization.slice(11)]);
    return new Response("", { status: 404 });
  };
  const env = { SESSION_SECRET: SECRET, GITHUB_CLIENT_ID: "Ov23li3cNdYJUxpl572P", GITHUB_CLIENT_SECRET: "cs", BADGE_ADMIN_TOKEN: "admin-token-0123456789abcdef" };
  return new BadgeService(new SqlBadgeBackend(sql), env, { fetchFn: gh, now: () => NOW });
}

/** Runs the web sign-in (login, then callback with the state cookie); returns the callback's status. */
async function signIn(svc, code) {
  const a = await call(svc, "GET", "/auth/login?next=%2Fu%2Falice");
  const cookie = a.headers.getSetCookie()[0].split(";")[0];
  const state = new URL(a.headers.get("Location")).searchParams.get("state");
  const b = await call(svc, "GET", `/auth/callback?code=${code}&state=${state}`, { headers: { Cookie: cookie } });
  return b.status;
}

test("sign-in stores the GitHub login and creation time", async () => {
  const sql = new Sql();
  const created = "2020-01-02T03:04:05Z";
  const svc = service(sql, { "code-a": { id: 42, login: "alice", created_at: created } });
  assert.equal(await signIn(svc, "code-a"), 302);
  assert.deepEqual(sql.account(42), { login: "alice", gh_created: Date.parse(created) });
});

test("sign-in with no usable creation date stores NULL", async () => {
  const sql = new Sql();
  const svc = service(sql, { "code-b": { id: 43, login: "bob", created_at: "not a date" } });
  assert.equal(await signIn(svc, "code-b"), 302);
  assert.deepEqual(sql.account(43), { login: "bob", gh_created: null });
});
