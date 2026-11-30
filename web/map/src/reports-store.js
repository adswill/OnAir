// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-store.js - the hub's SQLite tables for the per-mode "works / fails" reports (Durable Object storage, created with
// CREATE TABLE IF NOT EXISTS like the other tables: no wrangler migration).
//
// rp_reports one row per (mode, GitHub account): the latest verdict wins, a second write updates the row and never adds one
// rp_users   one row per GitHub account that reported: uid, login, the account's creation time and when it was last checked

const DAY_MS = 24 * 3600 * 1000;
const HOLD_MS = 30 * DAY_MS;

// The account table on its own, so the sign-in path can create it too (the hub builds ReportStore only when it needs it).
const USERS_DDL = `
  CREATE TABLE IF NOT EXISTS rp_users (
    uid INTEGER PRIMARY KEY,
    login TEXT NOT NULL,
    gh_created INTEGER,
    gh_checked INTEGER,
    last_write INTEGER
  );
`;

/**
 * Records one GitHub account at sign-in: login, and gh_created (ms since epoch, NULL when GitHub sent no usable date).
 * A later sign-in that gets no date keeps the date already stored.
 */
export function noteAccount(sql, uid, login, createdMs, nowMs) {
  sql.exec(USERS_DDL);
  sql.exec(
    `INSERT INTO rp_users (uid, login, gh_created, gh_checked) VALUES (?, ?, ?, ?)
     ON CONFLICT(uid) DO UPDATE SET login = excluded.login,
       gh_created = COALESCE(excluded.gh_created, rp_users.gh_created), gh_checked = excluded.gh_checked`,
    uid, login, createdMs ?? null, nowMs,
  );
}

/** True only when the account's creation time (row.gh_created, ms) is set and at least 30 days before now (ms). */
export function accountOldEnough(row, now) {
  return !!row && typeof row.gh_created === "number" && now - row.gh_created >= HOLD_MS;
}

export class ReportStore {
  constructor(sql) {
    this.sql = sql;
    sql.exec(`
      CREATE TABLE IF NOT EXISTS rp_reports (
        mode_id TEXT NOT NULL,
        uid INTEGER NOT NULL,
        verdict TEXT NOT NULL CHECK (verdict IN ('works', 'fails')),
        radio TEXT NOT NULL DEFAULT '',
        sample_rate INTEGER,
        version TEXT NOT NULL DEFAULT '',
        country TEXT NOT NULL DEFAULT '',
        note TEXT NOT NULL DEFAULT '',
        show_name INTEGER NOT NULL DEFAULT 0,
        created_at INTEGER NOT NULL,
        updated_at INTEGER NOT NULL,
        PRIMARY KEY (mode_id, uid)
      );
    `);
    sql.exec(USERS_DDL);
    sql.exec("CREATE TABLE IF NOT EXISTS rp_writes (uid INTEGER NOT NULL, at INTEGER NOT NULL);");
  }

  // The account row for one uid (gh_created in ms, or null when the account never signed in), or null when unknown.
  account(uid) {
    return this.sql.exec("SELECT login, gh_created FROM rp_users WHERE uid = ?", uid).toArray()[0] || null;
  }

  // Writes one account's report for one mode. Returns { created }: true only for the first write of that pair.
  upsert(modeId, uid, row, nowSec) {
    const existing = this.sql.exec("SELECT created_at FROM rp_reports WHERE mode_id = ? AND uid = ?", modeId, uid).toArray()[0];
    this.sql.exec(
      `INSERT INTO rp_reports (mode_id, uid, verdict, radio, sample_rate, version, country, note, show_name, created_at, updated_at)
       VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
       ON CONFLICT(mode_id, uid) DO UPDATE SET verdict=excluded.verdict, radio=excluded.radio, sample_rate=excluded.sample_rate,
         version=excluded.version, country=excluded.country, note=excluded.note, show_name=excluded.show_name, updated_at=excluded.updated_at`,
      modeId, uid, row.verdict, row.radio ?? "", row.sampleRate ?? null, row.version ?? "", row.country ?? "", row.note ?? "",
      row.showName ? 1 : 0, nowSec, nowSec,
    );
    return { created: !existing };
  }

  // One account's reports, newest first: its own rows only (the export and the page of its own reports).
  mine(uid) {
    return this.sql.exec(
      `SELECT mode_id AS mode, verdict, radio, sample_rate, version, country, note, show_name, created_at, updated_at
       FROM rp_reports WHERE uid = ? ORDER BY updated_at DESC`,
      uid,
    ).toArray();
  }

  // Removes every report of one account, and the account row (it is rebuilt at the next sign-in).
  deleteAll(uid) {
    this.sql.exec("DELETE FROM rp_reports WHERE uid = ?", uid);
    this.sql.exec("DELETE FROM rp_users WHERE uid = ?", uid);
  }

  // Removes one account's report for one mode. Returns the number of rows removed (0 or 1).
  deleteMode(uid, modeId) {
    const had = this.sql.exec("SELECT 1 AS x FROM rp_reports WHERE mode_id = ? AND uid = ?", modeId, uid).toArray().length;
    this.sql.exec("DELETE FROM rp_reports WHERE mode_id = ? AND uid = ?", modeId, uid);
    return had;
  }

  // Logs one accepted write (the rate limit reads these). Rows older than a day are dropped here.
  logWrite(uid, nowSec) {
    this.sql.exec("INSERT INTO rp_writes (uid, at) VALUES (?, ?)", uid, nowSec);
    this.sql.exec("DELETE FROM rp_writes WHERE at < ?", nowSec - 86400);
  }

  // How many writes one account made at or after sinceSec (unix seconds).
  writesSince(uid, sinceSec) {
    return this.sql.exec("SELECT COUNT(*) AS n FROM rp_writes WHERE uid = ? AND at >= ?", uid, sinceSec).toArray()[0].n;
  }

  // Counts one mode's reports. Only accounts whose GitHub account is older than 30 days count; younger ones (and reports
  // whose account row is unknown) are "pending". accounts = counted accounts (works + fails). nowMs: ms since epoch,
  // the same unit as rp_users.gh_created.
  counts(modeId, nowMs) {
    const cutoff = nowMs - HOLD_MS;
    const out = { works: 0, fails: 0, accounts: 0, pending: 0 };
    const rows = this.sql.exec(
      `SELECT r.verdict AS verdict, (u.gh_created IS NOT NULL AND u.gh_created <= ?) AS aged, COUNT(*) AS n
       FROM rp_reports r LEFT JOIN rp_users u ON u.uid = r.uid
       WHERE r.mode_id = ? GROUP BY r.verdict, aged`,
      cutoff, modeId,
    ).toArray();
    for (const r of rows) {
      if (!r.aged) { out.pending += r.n; continue; }
      out[r.verdict === "works" ? "works" : "fails"] += r.n;
      out.accounts += r.n;
    }
    return out;
  }

  // The most recent reports for one mode, newest first. The login is returned only when the account chose to show it.
  notes(modeId, limit) {
    return this.sql.exec(
      `SELECT r.verdict AS verdict, r.radio AS radio, r.version AS version, r.country AS country, r.note AS note,
         r.updated_at AS updated_at, r.show_name AS show_name, u.login AS login
       FROM rp_reports r LEFT JOIN rp_users u ON u.uid = r.uid
       WHERE r.mode_id = ? ORDER BY r.updated_at DESC LIMIT ?`,
      modeId, limit,
    ).toArray().map((r) => ({
      verdict: r.verdict,
      radio: r.radio,
      version: r.version,
      country: r.country,
      note: r.note,
      updated_at: r.updated_at,
      login: r.show_name ? (r.login ?? null) : null,
    }));
  }
}
