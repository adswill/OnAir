// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports.js - the write side of the per-mode reports: PUT /api/reports/<slug> saves one account's works/fails report for one
// mode. Auth is the same as the badge API (BadgeService.caller + guardChange: the app's Bearer token, or the website session
// cookie with the CSRF token). Only accounts older than 30 days may report (accountOldEnough); younger ones get 403.
//
// Responses: 200 { ok, created, counts }, 400 bad slug or body, 401 no session, 403 account too new or a bad cookie request.

import { REPORT_SLUGS } from "./reports-modes.js";
import { validateReport } from "./reports-validate.js";
import { accountOldEnough } from "./reports-store.js";

function jres(obj, status = 200) {
  return new Response(JSON.stringify(obj), { status, headers: { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" } });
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

/** Routes PUT /api/reports/<slug>; returns null for any other request so the caller can try its other routes. */
export async function handleReports(req, url, deps) {
  const m = /^\/api\/reports\/([^/]+)$/.exec(url.pathname);
  if (!m || req.method !== "PUT") return null;
  return putReport(req, m[1], deps);
}
