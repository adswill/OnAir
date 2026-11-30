// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Mobitex building blocks shared by the CubeSat framer (cubesat_more.cpp) and the Mobitex receiver (mobitex_rx.h).
#pragma once
#include <cstddef>
#include <cstdint>

namespace dect2::mobitex {

// Hamming(12,8) as Mobitex sends it: the 8 data bits in bits 11..4 of the 12-bit word, 4 parity bits in bits 3..0.
// One bit error per word is corrected.
int encode12(uint8_t m);
// 0 no error, 1 one bit corrected, 2 uncorrectable (m then holds the raw data bits).
int decode12(int cw, uint8_t& m);

// The 240 bit block interleaver: transmit bit i is sent at position interleaveIndex(i) of the block.
int interleaveIndex(int i);

// CRC-16 X.25 (reflected 0x1021, start 0xFFFF, final XOR 0xFFFF) and CRC-16 XMODEM (0x1021, start 0, no reflection).
uint16_t crc16X25(const uint8_t* d, size_t n);
uint16_t crc16Xmodem(const uint8_t* d, size_t n);

} // namespace dect2::mobitex
