// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Log tab of the Scan view (log_tab.cpp).
#pragma once
#include "dect2/scan/hit_log.h"
#include "dect2/scan/session.h"
struct App;

void logTab(App& a);                                      // draws the tab
dect2::scan::ScanSession& scanLogSession();               // the session the tab shows: the saved hits, then the ones logged this run
void scanLogHit(const dect2::scan::HitRecord& h);         // a finished hit: into the session, the hit index and the hit log file
