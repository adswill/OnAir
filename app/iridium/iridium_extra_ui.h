// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Iridium ACARS, packet dump and pager screens (tabs next to the Calls view, see iridium_ui.cpp).
#pragma once

struct App;

namespace iridiumui {

void acarsView(App& a);     // ACARS carried in short burst data: messages, aircraft, filters, copy / save
void packetsView(App& a);   // LAP / IDA traffic: joined packets and single frames, hex + ASCII, filters, copy / save
void sbdView(App& a);       // short burst data that is not ACARS: headers and payload as text / hex, filters, copy / save
void safetycastView(App& a); // Iridium SafetyCast maritime safety messages (carrier inferred, unverified on air)
void burstView(App& a);     // Iridium Burst: base64 + CRC-16 pager messages as bytes (hex + printable), SafetyCast found inside
void pagerView(App& a);     // paging channel: pager messages and the paged identities of the ring alerts, search

} // namespace iridiumui
