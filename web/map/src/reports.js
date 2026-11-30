// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports.js - the write side of the per-mode reports: PUT /api/reports/<slug> saves one account's works/fails report for one
// mode. Auth is the same as the badge API (BadgeService.caller + guardChange: the app's Bearer token, or the website session
// cookie with the CSRF token). Only accounts older than 30 days may report (accountOldEnough); younger ones get 403.
//
// Responses: 200 { ok, created, counts }, 400 bad slug or body, 401 no session, 403 account too new or a bad cookie request.
//
// Public reads (no session needed): GET /api/reports/summary[?mode=<slug>] gives the counts of every mode (or one), and
// GET /api/reports/mode/<slug>?limit=5 gives one mode's counts and its newest notes. Reporter names are never returned.

import { REPORT_SLUGS } from "./reports-modes.js";
import { validateReport } from "./reports-validate.js";
import { accountOldEnough } from "./reports-store.js";

const READ_CACHE = "public, max-age=60";

function jres(obj, status = 200, cache = "no-store") {
  return new Response(JSON.stringify(obj), { status, headers: { "Content-Type": "application/json; charset=utf-8", "Cache-Control": cache } });
}

/**
 * Saves one report. deps: { svc: BadgeService, store: ReportStore, nowMs }. Returns a Response.
 */
export async function putReport(req, slug, { svc, store, nowMs }) {
  if (!REPORT_SLUGS.has(slug)) return jres({ error: "unknown mode" }, 400);
  const who = await svc.caller(req);
  const refused = await svc.guardChange(req, who);
  if (refused) return refused;
  let body;
  try { body = await req.json(); } catch { return jres({ error: "bad json" }, 400); }
  const v = validateReport(body);
  if (!v.ok) return jres({ error: v.error }, 400);
  if (!accountOldEnough(store.account(who.uid), nowMs)) return jres({ error: "account too new" }, 403);
  const row = {
    verdict: v.value.verdict,
    radio: v.value.radio,
    sampleRate: v.value.sample_rate,
    version: v.value.version,
    country: v.value.country,
    note: v.value.note,
    showName: v.value.show_name,
  };
  const { created } = store.upsert(slug, who.uid, row, Math.floor(nowMs / 1000));
  return jres({ ok: true, created, counts: store.counts(slug, nowMs) }, 200);
}

/** GET /api/reports/summary[?mode=<slug>]: counts per mode, all modes when no mode is named. deps: { store, nowMs }. */
export function getSummary(url, { store, nowMs }) {
  const mode = url.searchParams.get("mode");
  if (mode !== null && !REPORT_SLUGS.has(mode)) return jres({ error: "unknown mode" }, 404);
  const modes = {};
  for (const slug of mode === null ? REPORT_SLUGS : [mode]) modes[slug] = store.counts(slug, nowMs);
  return jres({ modes }, 200, READ_CACHE);
}

// limit: the notes asked for, 1 to 50, default 5 (a missing or non-numeric value gives the default).
function noteLimit(raw) {
  const n = Number.parseInt(raw ?? "", 10);
  return Number.isFinite(n) ? Math.min(50, Math.max(1, n)) : 5;
}

/** GET /api/reports/mode/<slug>?limit=5: one mode's works/fails counts and its newest notes, without reporter names. */
export function getMode(slug, url, { store, nowMs }) {
  if (!REPORT_SLUGS.has(slug)) return jres({ error: "unknown mode" }, 404);
  const { works, fails } = store.counts(slug, nowMs);
  const notes = store.notes(slug, noteLimit(url.searchParams.get("limit")))
    .map(({ verdict, radio, version, country, note, updated_at }) => ({ verdict, radio, version, country, note, updated_at }));
  return jres({ works, fails, notes }, 200, READ_CACHE);
}

/** Routes GET /api/reports/summary, GET /api/reports/mode/<slug> and PUT /api/reports/<slug>; returns null for any other request. */
export async function handleReports(req, url, deps) {
  if (req.method === "GET") {
    if (url.pathname === "/api/reports/summary") return getSummary(url, deps);
    const mm = /^\/api\/reports\/mode\/([^/]+)$/.exec(url.pathname);
    return mm ? getMode(mm[1], url, deps) : null;
  }
  const m = /^\/api\/reports\/([^/]+)$/.exec(url.pathname);
  if (!m || req.method !== "PUT") return null;
  return putReport(req, m[1], deps);
}
