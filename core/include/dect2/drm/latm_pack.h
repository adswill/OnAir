// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LOAS / LATM packing of one xHE-AAC (USAC) access unit, for an optional run-time decoder that takes a LOAS stream (libxaac, with
// IA_ENHAACPLUS_DEC_CONFIG_PARAM_ISLOAS set). Pure byte code, no library: the layout follows ISO/IEC 14496-3 clauses 1.6.2 (AudioSyncStream)
// and 1.7.3 (StreamMuxConfig, PayloadLengthInfo) for one program, one layer, audioMuxVersion 1, allStreamsSameTimeFraming 1, frameLengthType 0.
//   AudioSyncStream: syncword 0x2B7 (11 bits), audioMuxLengthBytes (13 bits)
//   AudioMuxElement: useSameStreamMux 0, StreamMuxConfig, PayloadLengthInfo, PayloadMux (the access unit), byte alignment
// The ASC is written as ascLen bits = 8 * its byte count, so a trailing partial byte of the ASC is not representable (the DRM ASC is whole bytes).
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dect2 { namespace drm { namespace latm {

// Packs one access unit with its AudioSpecificConfig. Empty when the access unit or the element would not fit the 13-bit length field (8191 bytes).
std::vector<uint8_t> packLoas(const std::vector<uint8_t>& asc, const std::vector<uint8_t>& au);

// Reads back what packLoas() wrote (and nothing else: one program, one layer, no other data, no CRC): the ASC bytes and the access unit.
// False when the bytes are not that layout.
bool parseLoas(const uint8_t* data, size_t len, std::vector<uint8_t>& asc, std::vector<uint8_t>& au);

}}} // namespace dect2::drm::latm
