// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ISM sensors, the 4.9 addition: io-homecontrol (blinds, shutters, awnings and their remotes), 868 MHz. Only the clear frame header is
// decoded; the data behind it is shown as hex and never decrypted or checked.
//
// The layout is taken from two open documentation projects (facts only, the code is our own):
//   * Velocet/iown-homecontrol, CC0-1.0 (https://github.com/Velocet/iown-homecontrol): docs/radio.md (channels 868.25 / 868.95 / 869.85 MHz,
//     FSK, NRZ, 38.4 kbit/s, UART 8N1) and docs/linklayer.md (the CTRL0 and CTRL1 bits, node IDs, CRC-16 with polynomial 0x8408 reflected,
//     init 0, least significant byte first).
//   * laberning/home_io_control, MIT (https://github.com/laberning/home_io_control): the frame layout
//     [CTRL0][CTRL1][DST 3][SRC 3][CMD][DATA][MAC][CRC].
//
// On air, after a preamble of 0x55 bytes, the two bytes FF 33 end the preamble (the sync word is not named in the sources; this marker is
// taken from the "FF 33" of the preamble note). Each byte is one UART frame: start bit 0, the eight bits LSB first, stop bit 1.
//   byte 0   CTRL0: bits 7-6 order, bit 5 one-way (1) or two-way (0), bits 4-0 size = bytes from CTRL1 up to the end of the data (CRC excluded)
//   byte 1   CTRL1: bit 7 beacon, bit 6 routed, bit 5 power save, bit 4 ack capable, bits 3-2 unidentified, bits 1-0 protocol version
//   bytes 2-4 destination node ID, bytes 5-7 source node ID, byte 8 command ID
//   then 0 .. 21 bytes of data, then the CRC-16 over CTRL0 .. the last data byte, least significant byte first.
// The sources disagree on the minimum and maximum frame length, and one diagram puts the source before the destination; the tables and
// worked examples put the destination first, which is followed here. The CRC covering CTRL0 onwards is read from the link layer note.
#include <cstdio>
#include <string>
#include "ism_internal.h"

namespace dect2 {
namespace ism_detail {

namespace {
// CRC-16/KERMIT: reflected 0x8408, init 0, no final XOR
uint16_t crcKermit(const uint8_t* m, unsigned n) {
    uint16_t c = 0;
    for (unsigned i = 0; i < n; i++) {
        c ^= m[i];
        for (int j = 0; j < 8; j++) c = (c & 1) ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1);
    }
    return c;
}

// one UART byte at pos: start bit 0, eight bits LSB first, stop bit 1; false on a framing error or the end of the row
bool uartByte(const Bits& B, int row, unsigned pos, unsigned n, uint8_t& v) {
    if (pos + 10 > n) return false;
    if (B.bit(row, pos) != 0 || B.bit(row, pos + 9) != 1) return false;
    v = 0;
    for (unsigned i = 0; i < 8; i++) v |= (uint8_t)(B.bit(row, pos + 1 + i) << i);
    return true;
}

std::string hexOf(const uint8_t* p, unsigned n) {
    std::string s;
    char b[4];
    for (unsigned i = 0; i < n; i++) { snprintf(b, sizeof b, "%02X", p[i]); s += b; }
    return s;
}
} // namespace

void decIohome(Bits& B, Out& out) {
    // "0 11111111 1" is the UART frame of FF, "0 11001100 1" the UART frame of 33 (LSB first)
    static const uint8_t sync[20] = {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1};
    for (int row = 0; row < B.rows(); row++) {
        const unsigned n = B.n[row];
        for (unsigned s = 0; s + 20 + 10 * 11 <= n; s++) {
            bool hit = true;
            for (unsigned i = 0; i < 20 && hit; i++) hit = B.bit(row, s + i) == sync[i];
            if (!hit) continue;
            const unsigned p0 = s + 20;
            uint8_t f[32] = {0};
            if (!uartByte(B, row, p0, n, f[0])) continue;
            const unsigned total = (f[0] & 0x1F) + 3;   // CTRL0, the size, the CRC
            if (total < 11 || total > 32) continue;     // shorter than the header and CRC, or longer than a frame
            bool ok = true;
            for (unsigned k = 1; k < total && ok; k++) ok = uartByte(B, row, p0 + 10 * k, n, f[k]);
            if (!ok) continue;
            const uint16_t crc = (uint16_t)(f[total - 2] | (f[total - 1] << 8));
            if (crcKermit(f, total - 2) != crc) continue;

            const unsigned dataLen = total - 11;
            IsmReading R = mk("io-homecontrol", "Remote", hexOf(f + 5, 3), "CRC");
            R.addText("Control 0", hexOf(f, 1));
            R.addText("Protocol mode", (f[0] & 0x20) ? "one-way" : "two-way");
            R.add("Order", (f[0] >> 6) & 3, "", 0);
            R.add("Size", f[0] & 0x1F, "", 0);
            R.addText("Control 1", hexOf(f + 1, 1));
            R.add("Beacon", (f[1] >> 7) & 1, "", 0);
            R.add("Routed", (f[1] >> 6) & 1, "", 0);
            R.add("Power save", (f[1] >> 5) & 1, "", 0);
            R.add("Ack capable", (f[1] >> 4) & 1, "", 0);
            R.add("Protocol version", f[1] & 3, "", 0);
            R.addText("Destination", hexOf(f + 2, 3));
            R.addText("Source", hexOf(f + 5, 3));
            R.addText("Command", hexOf(f + 8, 1));
            R.addText("Data (encrypted or authenticated, not decrypted)", dataLen ? hexOf(f + 9, dataLen) : std::string("none"));
            out.push_back(R);
            s = p0 + 10 * total - 1;   // the next frame in this row starts after this one
        }
    }
}

} // namespace ism_detail
} // namespace dect2
