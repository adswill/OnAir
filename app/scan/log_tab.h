// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Log tab of the Scan view (log_tab.cpp).
#pragma once
#include "dect2/scan/session.h"
struct App;

void logTab(App& a);                                      // draws the tab
dect2::scan::ScanSession& scanLogSession();               // the session the tab shows; the hunt logs its hits into it
