// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// OpenWebRX (a web SDR, WebSocket port 8073): what the app asks of the source beyond the IqSource interface. The source is core/src/source/source_openwebrx.cpp.
#pragma once
#include <string>

namespace dect2 {

// The WebSocket path of a server whose address is host:port (the nativeArgs of its device entry); "" or unset = "/ws/". Kept in the network radio's list entry
// and handed to the source by netRadioDevices().
void openWebRxSetPath(const std::string& hostPort, const std::string& path);

} // namespace dect2
