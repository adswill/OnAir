// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ISM remotes, the 4.9 addition: KeeLoq code-hopping remotes (Microchip HCS200 / HCS300 family), 66-bit frame, pulse-width coding, 433 / 315 MHz.
//
// The frame layout is taken from rtl_433 src/devices/hcs200.c (GPL-2.0 or later, Copyright (C) 2019 667bdrm, https://github.com/merbanan/rtl_433):
// facts only, the code is our own. 66 bits sent LSB first, after 12 short pulses and a 4400 us gap:
//   bits  0-31  encrypted hopping code: shown as 8 hex digits, never decrypted (no keys in this decoder)
//   bits 32-59  28-bit serial number
//   bits 60-63  button status, sent in the order S3, S0, S1, S2
//   bit  64     battery low
//   bit  65     repeat flag, as rtl_433 reads it. The same rtl_433 file lists this bit as "Fixed 1" in its header: the value is shown, not checked
// Button number = S3 * 8 + S2 * 4 + S1 * 2 + S0, the number rtl_433 prints. There is no check value in the frame, so a frame is accepted by its
// warm-up and its length only.
//
// Timings (rtl_433 r_device for hcs200): a short pulse of 370 us is a 1, a long pulse of 772 us is a 0, tolerance 152 us, gap 1500 us, reset 9000 us.
#include "ism_internal.h"

namespace dect2 {
namespace ism_detail {

void decKeeLoq(Bits& B, Out& out) {
    for (int row = 1; row < B.rows(); row++) {
        if (B.n[row] != 66 || B.n[row - 1] != 12) continue;
        bool warm = true;   // the 12 short pulses before the frame
        for (unsigned k = 0; k < 12; k++) if (!B.bit(row - 1, k)) warm = false;
        if (!warm) continue;
        auto rb = [&](unsigned k) { return (uint32_t)B.bit(row, k); };
        uint32_t hop = 0, serial = 0;
        for (unsigned k = 0; k < 32; k++) hop |= rb(k) << k;
        for (unsigned j = 0; j < 28; j++) serial |= rb(32 + j) << j;
        const int btn = (int)(rb(60) << 3 | rb(63) << 2 | rb(62) << 1 | rb(61));
        char id[9], hex[9];
        snprintf(id, sizeof id, "%07X", (unsigned)serial);
        snprintf(hex, sizeof hex, "%08X", (unsigned)hop);
        IsmReading R = mk("KeeLoq-HCS200", "Remote", id, "REPEAT");   // no check value in the frame: several identical rows
        R.battery = rb(64) ? 0 : 1;
        R.add("Button", btn, "", 0);
        R.add("Repeat", (double)rb(65), "", 0);
        R.addText("Hopping code", hex);
        out.push_back(R);
        return;
    }
}

} // namespace ism_detail
} // namespace dect2
