// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "view_switch.h"

View currentView() {
    bool& tx = txViewFlag();
    bool& ham = hamViewFlag();
    bool& scan = scanViewFlag();
    if (tx) { ham = false; scan = false; return View::Tx; }
    if (ham) { scan = false; return View::Ham; }
    return scan ? View::Scan : View::Rx;
}

void setView(View v) {
    txViewFlag() = v == View::Tx;
    hamViewFlag() = v == View::Ham;
    scanViewFlag() = v == View::Scan;
}
