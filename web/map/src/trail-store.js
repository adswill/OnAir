// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// trail-store.js - keeps the bounded position history per track. All SQL lives in SqlBackend so the
// logic in TrailStore can be tested against an in-memory backend (test/trail-store.test.js).
import {
  TRAIL_RULES, GLOBAL_TRAIL_CAP, kindOfId, ruleFor, shouldKeep, wirePoint, overflowCount, MAX_POINTS_PER_TRACK,
} from "./trail.js";

export class SqlBackend {
  constructor(sql) {
    this.sql = sql;
    // CREATE IF NOT EXISTS inside the Durable Object: no wrangler migration is needed for a new table.
    sql.exec(`
      CREATE TABLE IF NOT EXISTS trails (
        id TEXT NOT NULL,
        kind TEXT NOT NULL,
        t INTEGER NOT NULL,
        lat REAL NOT NULL,
        lon REAL NOT NULL,
        alt REAL,
        hdg REAL
      );
      CREATE INDEX IF NOT EXISTS idx_trails_id_t ON trails(id, t);
      DROP INDEX IF EXISTS idx_trails_kind_t;
    `);
    // The (kind, t) index was dropped: it cost one more billed row written for every trail point. Expiry by kind now scans
    // the table once per prune (every few minutes); rows read are billed at a thousandth of rows written.
  }
  last(id) {
    const r = this.sql.exec("SELECT t, lat, lon, hdg FROM trails WHERE id = ? ORDER BY t DESC LIMIT 1", id).toArray()[0];
    return r ? { t: r.t, lat: r.lat, lon: r.lon, hdg: r.hdg } : null;
  }
  count(id) {
    const r = this.sql.exec("SELECT COUNT(*) AS n FROM trails WHERE id = ?", id).toArray()[0];
    return r ? r.n : 0;
  }
  insert(id, kind, p) {
    this.sql.exec("INSERT INTO trails (id, kind, t, lat, lon, alt, hdg) VALUES (?, ?, ?, ?, ?, ?, ?)",
      id, kind, p.t, p.lat, p.lon, p.alt, p.hdg);
  }
  deleteOldest(id, n) {
    this.sql.exec("DELETE FROM trails WHERE rowid IN (SELECT rowid FROM trails WHERE id = ? ORDER BY t LIMIT ?)", id, n);
  }
  deleteBefore(kind, cutoff) {
    this.sql.exec("DELETE FROM trails WHERE kind = ? AND t < ?", kind, cutoff);
  }
  /** One DELETE for every kind: rules = { kind: { windowMs } }. */
  deleteExpired(rules, now) {
    const when = Object.entries(rules).map(([k, r]) => `WHEN '${k}' THEN ${Math.round(r.windowMs)}`).join(" ");
    this.sql.exec(`DELETE FROM trails WHERE t < ? - CASE kind ${when} ELSE 0 END`, now);
  }
  deleteOrphans() {
    this.sql.exec("DELETE FROM trails WHERE id NOT IN (SELECT id FROM tracks)");
  }
  total() {
    const r = this.sql.exec("SELECT COUNT(*) AS n FROM trails").toArray()[0];
    return r ? r.n : 0;
  }
  deleteOldestGlobal(n) {
    this.sql.exec("DELETE FROM trails WHERE rowid IN (SELECT rowid FROM trails ORDER BY t LIMIT ?)", n);
  }
  read(id, limit) {
    // newest `limit` rows, returned oldest first
    return this.sql.exec(
      "SELECT t, lat, lon, alt, hdg FROM (SELECT t, lat, lon, alt, hdg FROM trails WHERE id = ? ORDER BY t DESC LIMIT ?) ORDER BY t",
      id, limit,
    ).toArray();
  }
  readAll() {
    return this.sql.exec("SELECT id, t, lat, lon, alt, hdg FROM trails ORDER BY id, t").toArray();
  }
}

/**
 * MemSnapBackend - the trails in memory, saved as one row per track every SNAP_MS (default 10 min).
 * The SQL backend wrote one billed row per trail point (plus its index row, plus a delete at the cap): about 2.4 million
 * rows a day with ~100 aircraft (Cloudflare bill, Nov 2026). Here a point costs nothing; a snapshot writes one row per
 * track whose trail changed. A restart loses at most SNAP_MS of history.
 */
export const SNAP_MS = 600_000;
export class MemSnapBackend {
  constructor(sql, { aliveIds = null } = {}) {
    this.sql = sql;
    this.aliveIds = aliveIds;       // () => Set of live track ids (orphan clean-up); null: read the tracks table
    this.byId = new Map();          // id -> { kind, rows: [{t, lat, lon, alt, hdg}] oldest first }
    this.dirty = new Set();
    this.gone = new Set();
    this.n = 0;
    this.lastSnap = 0;
    sql.exec("CREATE TABLE IF NOT EXISTS trail_snap (id TEXT PRIMARY KEY, kind TEXT NOT NULL, json TEXT NOT NULL)");
    for (const r of sql.exec("SELECT id, kind, json FROM trail_snap").toArray()) {
      try { const rows = JSON.parse(r.json); this.byId.set(r.id, { kind: r.kind, rows }); this.n += rows.length; } catch { /* a damaged row is dropped */ }
    }
    // the old per-point table: moved into memory once, then dropped
    const old = sql.exec("SELECT name FROM sqlite_master WHERE type = 'table' AND name = 'trails'").toArray();
    if (old.length) {
      for (const r of sql.exec("SELECT id, kind, t, lat, lon, alt, hdg FROM trails ORDER BY id, t").toArray()) {
        if (this.byId.has(r.id) && !this.dirty.has(r.id)) continue;   // the snapshot already has it
        this.insert(r.id, r.kind, { t: r.t, lat: r.lat, lon: r.lon, alt: r.alt, hdg: r.hdg });
      }
      sql.exec("DROP TABLE trails");
    }
  }
  entry(id) { return this.byId.get(id); }
  last(id) { const e = this.byId.get(id); return e && e.rows.length ? { ...e.rows[e.rows.length - 1] } : null; }
  count(id) { const e = this.byId.get(id); return e ? e.rows.length : 0; }
  insert(id, kind, p) {
    let e = this.byId.get(id);
    if (!e) { e = { kind, rows: [] }; this.byId.set(id, e); }
    e.rows.push({ t: p.t, lat: p.lat, lon: p.lon, alt: p.alt ?? null, hdg: p.hdg ?? null });
    this.n++; this.dirty.add(id); this.gone.delete(id);
  }
  drop(id) { const e = this.byId.get(id); if (!e) return; this.n -= e.rows.length; this.byId.delete(id); this.dirty.delete(id); this.gone.add(id); }
  deleteOldest(id, k) {
    const e = this.byId.get(id); if (!e || k <= 0) return;
    const cut = Math.min(k, e.rows.length); e.rows.splice(0, cut); this.n -= cut; this.dirty.add(id);
    if (!e.rows.length) this.drop(id);
  }
  deleteBefore(kind, cutoff) {
    for (const [id, e] of this.byId) {
      if (e.kind !== kind) continue;
      let i = 0; while (i < e.rows.length && e.rows[i].t < cutoff) i++;
      if (i) { e.rows.splice(0, i); this.n -= i; this.dirty.add(id); if (!e.rows.length) this.drop(id); }
    }
  }
  deleteExpired(rules, now) { for (const [kind, r] of Object.entries(rules)) this.deleteBefore(kind, now - r.windowMs); }
  deleteOrphans() {
    const alive = this.aliveIds ? this.aliveIds() : new Set(this.sql.exec("SELECT id FROM tracks").toArray().map((r) => r.id));
    for (const id of [...this.byId.keys()]) if (!alive.has(id)) this.drop(id);
  }
  total() { return this.n; }
  deleteOldestGlobal(k) {
    const all = [];
    for (const [id, e] of this.byId) for (const r of e.rows) all.push([r.t, id]);
    all.sort((a, b) => a[0] - b[0]);
    const per = new Map();
    for (const [, id] of all.slice(0, k)) per.set(id, (per.get(id) || 0) + 1);
    for (const [id, c] of per) this.deleteOldest(id, c);
  }
  read(id, limit) { const e = this.byId.get(id); return e ? e.rows.slice(-limit).map((r) => ({ ...r })) : []; }
  readAll() {
    const out = [];
    for (const id of [...this.byId.keys()].sort()) for (const r of this.byId.get(id).rows) out.push({ id, ...r });
    return out;
  }
  /** Save changed trails, one row each, at most every SNAP_MS. Call inside the hub's flush transaction. Returns rows written. */
  snapshot(now, force = false) {
    if (!force && now - this.lastSnap < SNAP_MS) return 0;
    this.lastSnap = now;
    let w = 0;
    for (const id of this.gone) { this.sql.exec("DELETE FROM trail_snap WHERE id = ?", id); w++; }
    this.gone.clear();
    for (const id of this.dirty) {
      const e = this.byId.get(id); if (!e) continue;
      this.sql.exec("INSERT INTO trail_snap (id, kind, json) VALUES (?, ?, ?) ON CONFLICT(id) DO UPDATE SET kind=excluded.kind, json=excluded.json",
        id, e.kind, JSON.stringify(e.rows));
      w++;
    }
    this.dirty.clear();
    return w;
  }
}

export class TrailStore {
  /** buffer: collect inserts in memory and write them in one batch on flush() (the hub does this inside its flush transaction). */
  constructor(backend, { buffer = false } = {}) {
    this.db = backend;
    this.buffer = buffer;
    this.pending = [];         // [{ id, kind, row }]
    this.trim = new Map();     // id -> rows to delete from the front after the pending inserts
    this.cache = new Map(); // id -> { last, n, seen }
  }

  state(id, now) {
    let s = this.cache.get(id);
    if (!s) {
      s = { last: this.db.last(id), n: 0, seen: now };
      s.n = s.last ? this.db.count(id) : 0;
      this.cache.set(id, s);
    }
    s.seen = now;
    return s;
  }

  /** Record one accepted fix: p = {t, lat, lon, alt, hdg}. Returns true when a row was written. */
  record(id, p, now) {
    const kind = kindOfId(id);
    const rule = ruleFor(kind);
    if (!rule) return false;
    if (p.t < now - rule.windowMs) return false;
    const s = this.state(id, now);
    if (!shouldKeep(s.last, p, rule.stepMs)) return false;
    const row = { t: p.t, lat: p.lat, lon: p.lon, alt: p.alt ?? null, hdg: p.hdg ?? null };
    if (this.buffer) this.pending.push({ id, kind, row }); else this.db.insert(id, kind, row);
    s.last = row;
    s.n += 1;
    const over = overflowCount(s.n, rule.max);
    if (over) {
      if (this.buffer) this.trim.set(id, (this.trim.get(id) || 0) + over); else this.db.deleteOldest(id, over);
      s.n -= over;
    }
    return true;
  }

  /** Write what record() collected (no-op when not buffering). Call inside one storage transaction. */
  flush() {
    if (!this.pending.length && !this.trim.size) return 0;
    const n = this.pending.length;
    for (const { id, kind, row } of this.pending) this.db.insert(id, kind, row);
    this.pending = [];
    for (const [id, over] of this.trim) this.db.deleteOldest(id, over);
    this.trim.clear();
    return n;
  }

  /** Called from the hub's periodic prune: expiry by kind window, orphans (track gone), global cap, cache cleanup. */
  prune(now) {
    this.flush();
    if (this.db.deleteExpired) this.db.deleteExpired(TRAIL_RULES, now);
    else for (const kind of Object.keys(TRAIL_RULES)) this.db.deleteBefore(kind, now - TRAIL_RULES[kind].windowMs);
    this.db.deleteOrphans();
    const extra = this.db.total() - GLOBAL_TRAIL_CAP;
    if (extra > 0) this.db.deleteOldestGlobal(extra + Math.ceil(GLOBAL_TRAIL_CAP * 0.05));
    // Counts may have changed under the cache (expiry, orphans): clear it, entries are re-read lazily on the next fix.
    // CACHE_MS only matters between prunes, which run every ~45 s, so it is simply that interval.
    this.cache.clear();
  }

  /** { id: [wire points] } for the given ids (unknown / empty ids are omitted). */
  get(ids) {
    this.flush();
    const out = {};
    for (const id of ids) {
      const rows = this.db.read(id, MAX_POINTS_PER_TRACK);
      if (rows.length) out[id] = rows.map((r) => wirePoint({ t: r.t, lat: r.lat, lon: r.lon, alt: r.alt, hdg: r.hdg }));
    }
    return out;
  }

  /** Every trail, grouped by id (for /live?trails=1). */
  all() {
    this.flush();
    const out = {};
    for (const r of this.db.readAll()) (out[r.id] || (out[r.id] = [])).push(wirePoint({ t: r.t, lat: r.lat, lon: r.lon, alt: r.alt, hdg: r.hdg }));
    return out;
  }
}
