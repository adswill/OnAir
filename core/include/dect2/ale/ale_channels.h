// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The HF ALE channel list the user edits: frequency in kHz (upper sideband dial), a label, enabled or not. The list order is the scan
// order. The built-in list (alePresets) is the default.
#pragma once
#include <string>
#include <vector>

namespace dect2 {

struct AleChannel {
    double khz = 0;
    std::string label;
    bool on = true;
};

// The ALE dial range the receiver covers (ModeTuning: 1.5 to 30 MHz).
bool aleValidKhz(double khz);

// The built-in list: the common HF ALE channels, all enabled.
std::vector<AleChannel> aleDefaultChannels();

// Appends a channel. False when the frequency is outside the ALE range (the list is unchanged).
bool aleAddChannel(std::vector<AleChannel>& v, double khz, const std::string& label);

// Moves channel i one place up (dir -1) or down (dir +1). Out-of-range moves are no-ops.
void aleMoveChannel(std::vector<AleChannel>& v, size_t i, int dir);

// "v1:" then one record per channel, records split by ';' and fields by ',': kHz, enabled (1 or 0), label. Label bytes other than
// letters, digits, space and a few marks are %XX, so no separator or control character reaches the settings file.
std::string aleChannelsEncode(const std::vector<AleChannel>& v);

// Reads that. A damaged record, or one off the ALE range, is skipped and the rest kept. Empty or unreadable text gives an empty list.
std::vector<AleChannel> aleChannelsDecode(const std::string& s);

// The enabled channels in list order, as dial frequencies in Hz: the order the scanner visits them.
std::vector<double> aleScanOrderHz(const std::vector<AleChannel>& v);

// The list in use by the receiver's scan. Until aleSetChannels is called it is the built-in list. Thread-safe.
void aleSetChannels(const std::vector<AleChannel>& v);
std::vector<AleChannel> aleActiveChannels();
std::vector<double> aleActiveHz();   // aleScanOrderHz(aleActiveChannels())

} // namespace dect2
