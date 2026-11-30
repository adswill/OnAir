// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The hunt on the spectrum: "Scan" dropdown (range, target, bandwidth, Start / Stop) and the hand-off. The sweep runs on a worker thread; on a
// proof the radio is retuned live to the hit, the decoder of the mode starts with the pre-roll, the carrier is followed, and after the hang
// the sweep starts again by itself.
#pragma once
#include "../app.h"

namespace huntrun {
bool running();
void stop();
void dropdown(App& a, double viewLoHz, double viewHiHz);   // the "Scan" button + pop-up; viewLoHz / viewHiHz: the visible span (0: unknown)
void tick(App& a);                                          // every frame: takes a lock, parks, follows the carrier, resumes
}  // namespace huntrun
