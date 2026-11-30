// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-store.js - the hub's SQLite tables for the per-mode "works / fails" reports (Durable Object storage, created with
// CREATE TABLE IF NOT EXISTS like the other tables: no wrangler migration).
//
// rp_reports one row per (mode, GitHub account): the latest verdict wins, a second write updates the row and never adds one
// rp_users   one row per GitHub account that reported: uid, login, the account's creation time and when it was last checked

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
      CREATE TABLE IF NOT EXISTS rp_users (
        uid INTEGER PRIMARY KEY,
        login TEXT NOT NULL,
        gh_created INTEGER,
        gh_checked INTEGER,
        last_write INTEGER
      );
    `);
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
}
