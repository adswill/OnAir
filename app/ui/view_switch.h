// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The top-level view: exactly one of RX, TX, Ham or Scan is showing. Never saved; the program opens in RX.
#pragma once

enum class View { Rx = 0, Tx = 1, Ham = 2, Scan = 3 };

bool& txViewFlag();    // app/panels/tx_ui.cpp
bool& hamViewFlag();   // app/ham/ham_ui.cpp
bool& scanViewFlag();  // app/scan/scan_view.cpp

View currentView();         // also repairs flags set by another route (a menu item): TX wins, then Ham, then Scan
void setView(View v);       // shows v and clears the other flags
