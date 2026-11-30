// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ISM sensors, the 4.9 addition: Somfy RTS remote-control frames (433.42 MHz OOK, 604 us bit, Manchester data). Receive only.
//
// Layout facts from rtl_433 src/devices/somfy_rts.c (GPL-2.0-or-later, Matthias Schulz and contributors) and the Pushstack
// "Somfy RTS protocol" write-up (https://pushstack.wordpress.com/somfy-rts-protocol/). The code is our own.
// A frame is a preamble (a 49, 48 or 25 bit run of the 0xF0 pattern, then a 1 and 0 sync), then 56 Manchester data bits = 7 bytes:
//   byte 0      seed (the scrambler key), shown as hex
//   byte 1      high nibble: control code; low nibble: XOR of all nibbles of the frame (checksum)
//   byte 2-3    rolling counter, big endian, shown as received
//   byte 4-6    remote control address, little endian (shown as six hex digits)
// Bytes 1 .. 6 are scrambled: each is XORed with the scrambled byte before it. Descrambling and the nibble checksum are checked.
// The control code 0xF is the quirk of some remotes (TEL-FIX, RadioLoop roller shades): the button is then in the seed's low nibble.
// Nothing is decrypted or replayed; the seed and counter are only displayed.
#include "ism_internal.h"

namespace dect2 {
namespace ism_detail {

namespace {
const char* const kControl[16] = {"?", "My", "Up", "My + Up", "Down", "My + Down", "Up + Down", "My + Up + Down",
                                  "Prog", "Sun + Flag", "Flag", "?", "?", "?", "?", "?"};
const char* const kSeedButton[16] = {"?", "?", "?", "?", "?", "Stop", "Up", "?", "Down", "?", "?", "?", "Prog", "?", "?", "?"};
} // namespace

void decSomfyRts(Bits& B, Out& out) {
    // the first 49 / 48 bits of the retransmission preamble (one bit short on some bit rates), the first 25 bits of the first frame
    static const uint8_t kLong[7] = {0xF0, 0xF0, 0xF0, 0xF0, 0xF0, 0xFF, 0x00};
    static const uint8_t kRate[7] = {0xF0, 0xF0, 0xF0, 0xF0, 0xF0, 0xFE, 0x00};
    static const uint8_t kFirst[4] = {0xF0, 0xF0, 0xFF, 0x00};
    struct Pre { const uint8_t* p; unsigned len; };
    static const Pre pres[3] = {{kLong, 49}, {kRate, 48}, {kFirst, 25}};
    for (int row = 0; row < B.rows(); row++) {
        for (const Pre& pr : pres) {
            unsigned pos = 0;
            for (;;) {
                const unsigned s = B.search(row, pos, pr.p, pr.len);
                if (s >= B.n[row]) break;
                pos = s + 1;
                const unsigned bp = s + pr.len;
                if (bp + 56 * 2 > B.n[row]) continue;
                Bits d;
                manchester(B, row, bp, d, 56);
                if (d.n[0] < 56) continue;
                uint8_t b[7] = {0};
                d.extract(0, 0, b, 56);
                for (int i = 6; i > 0; i--) b[i] = (uint8_t)(b[i] ^ b[i - 1]);   // descramble
                const uint8_t x = xorBytes(b, 7);
                if (((x & 0xF) ^ (x >> 4)) != 0) continue;                          // the nibble checksum of the frame
                const int seed = b[0];
                const int control = b[1] >> 4;
                const int counter = (b[2] << 8) | b[3];
                const unsigned address = (unsigned)(b[6] << 16 | b[5] << 8 | b[4]);
                const bool retransmission = pr.len > 30;
                const char* button = kControl[control];
                if (control == 0xF) button = kSeedButton[seed & 0xF];   // the remote quirk: the button is in the seed
                IsmReading R = mk("Somfy-RTS", "Remote", hexU(address, 6), "CHECKSUM");
                R.addText("Control", button);
                R.addText("Seed", hexs((unsigned)seed, 2));
                R.add("Counter", counter, "", 0);
                R.add("Retransmission", retransmission ? 1 : 0, "", 0);
                out.push_back(R);
            }
        }
    }
}

} // namespace ism_detail
} // namespace dect2
