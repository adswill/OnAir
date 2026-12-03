// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// An APRS station symbol drawn with vector icons (no artwork), shared by the Decode map and the APRS mode's own map (app/map/map_ui.cpp).
#pragma once
#include "imgui.h"

// icon: a dect2::AprsIcon (dect2::aprsIconFor), r: half the box size, col: the fill, overlay: the table overlay character or 0
void drawAprsIcon(ImDrawList* dl, ImVec2 q, int icon, float r, ImU32 col, char overlay);
