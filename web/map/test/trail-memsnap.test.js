// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// trail-memsnap.test.js - trails in memory with one snapshot row per track: no SQL write per point, restart from the snapshot,
// migration of the old per-point table, and far fewer rows written than the per-point backend.
import test from "node:test";
import assert from "node:assert/strict";
import { TrailStore, MemSnapBackend, SNAP_MS } from "../src/trail-store.js";

// a tiny stand-in for the Durable Object SQL API: only the statements MemSnapBackend uses; counts rows written
class FakeSql {
  constructor() { this.snap = new Map(); this.trails = null; this.tracks = new Set(); this.written = 0; }
  exec(q, ...a) {
    const rows = (r) => ({ toArray: () => r });
    if (/^CREATE TABLE IF NOT EXISTS trail_snap/.test(q)) return rows([]);
    if (/^SELECT id, kind, json FROM trail_snap/.test(q)) return rows([...this.snap].map(([id, v]) => ({ id, ...v })));
    if (/sqlite_master/.test(q)) return rows(this.trails ? [{ name: "trails" }] : []);
    if (/^SELECT id, kind, t, lat, lon, alt, hdg FROM trails/.test(q)) return rows(this.trails || []);
    if (/^DROP TABLE trails/.test(q)) { this.trails = null; return rows([]); }
    if (/^DELETE FROM trail_snap/.test(q)) { this.snap.delete(a[0]); this.written++; return rows([]); }
    if (/^INSERT INTO trail_snap/.test(q)) { this.snap.set(a[0], { kind: a[1], json: a[2] }); this.written++; return rows([]); }
    if (/^SELECT id FROM tracks/.test(q)) return rows([...this.tracks].map((id) => ({ id })));
    throw new Error("unexpected SQL: " + q);
  }
}
const NOW = 1_800_000_000_000;
const fix = (i) => ({ t: NOW - 3600e3 + i * 10000, lat: 25 + i * 0.01, lon: 55, alt: 30000, hdg: 0 });

test("points cost no SQL write; one row per changed track per snapshot", () => {
  const sql = new FakeSql(); const db = new MemSnapBackend(sql); const s = new TrailStore(db, { buffer: true });
  for (let k = 0; k < 50; k++) for (let i = 0; i < 300; i++) s.record("aircraft:A" + k, fix(i), NOW);
  s.flush();
  assert.equal(sql.written, 0, "no SQL per point");
  assert.equal(db.snapshot(NOW), 50, "one row per track");
  assert.equal(db.snapshot(NOW + 1000), 0, "not again before SNAP_MS");
  assert.equal(db.snapshot(NOW + SNAP_MS), 0, "nothing changed: nothing written");
});

test("a restart reads the snapshot back", () => {
  const sql = new FakeSql(); const db = new MemSnapBackend(sql); const s = new TrailStore(db, { buffer: true });
  for (let i = 0; i < 5; i++) s.record("vessel:123", { ...fix(i), t: NOW - 3600e3 + i * 60000 }, NOW);
  s.flush(); db.snapshot(NOW, true);
  const s2 = new TrailStore(new MemSnapBackend(sql), { buffer: true });
  assert.equal(s2.get(["vessel:123"])["vessel:123"].length, 5);
});

test("the old per-point table is moved into memory once and dropped", () => {
  const sql = new FakeSql();
  sql.trails = [0, 1, 2].map((i) => ({ id: "aircraft:OLD", kind: "aircraft", ...fix(i) }));
  const db = new MemSnapBackend(sql);
  assert.equal(sql.trails, null, "dropped");
  assert.equal(db.count("aircraft:OLD"), 3);
  assert.equal(db.snapshot(NOW, true), 1, "saved as one snapshot row");
});

test("orphans, expiry and the global cap work in memory", () => {
  const sql = new FakeSql(); const db = new MemSnapBackend(sql); const s = new TrailStore(db, { buffer: true });
  for (let i = 0; i < 3; i++) { s.record("aircraft:X", fix(i), NOW); s.record("aircraft:Y", fix(i), NOW); }
  s.flush();
  sql.tracks.add("aircraft:X");
  s.prune(NOW);
  assert.equal(db.count("aircraft:Y"), 0, "orphan gone");
  assert.ok(db.count("aircraft:X") > 0);
  s.prune(NOW + 2 * 3600e3);
  assert.equal(db.total(), 0, "expired after the window");
  assert.equal(db.snapshot(NOW + 2 * 3600e3, true), 2, "both deletions saved");
});
