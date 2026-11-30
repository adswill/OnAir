// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Scan view: a tab bar (Hunt, Channels, Radios, Lists, Log, Learn) shown in place of the receiver.
#pragma once
struct App;

bool& scanViewFlag();   // the Scan view is showing (never saved; DECT2_SCANVIEW=1 opens it)
void scanPanel(App& a);   // the body of the Scan view
