// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The RX / TX / Ham / Scan switch: one wide segmented bar, icon and word on each segment, the current view filled with the accent colour.
#pragma once

// Draws the bar at the cursor and returns its width. totalW > 0 stretches it to that width (touch sheet); 0 = natural width.
// transmitting: the TX segment gets a red outline while a transmission runs.
float drawViewSwitch(bool transmitting, float totalW = 0.f);
