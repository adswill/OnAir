// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Discard by the retune timestamp. After a retune the samples that were already in the USB pipeline are from the old frequency. With the
// small scan-mode transfers (16 KiB) the radio has settled kSettleBlocks blocks after the retune command, so the wait is the time left
// until that moment, not a fixed sleep after the retune call returns. Pure functions (no radio), unit-tested.
#pragma once
#include <algorithm>
#include <cstddef>

namespace dect2 {
namespace sweep {

constexpr size_t kScanBlockBytes = 16384;     // the USB transfer in scan mode (normal streaming: 256 KiB)
constexpr size_t kStreamBlockBytes = 262144;

// seconds of IQ in one USB block (8-bit IQ: 2 bytes per sample)
inline double blockSeconds(size_t blockBytes, double rateHz) { return rateHz > 0 ? (double)blockBytes / 2.0 / rateHz : 0; }

// How long to wait from nowSec so that everything after is clean: the retune command started at retuneStartSec, the measured settle
// (calibrateSettle, which already includes the retune call itself) is settleSec. Never negative; 0 when the moment has passed.
inline double settleRemainingSec(double nowSec, double retuneStartSec, double settleSec) {
    return std::max(0.0, retuneStartSec + settleSec - nowSec);
}

// Block-wise form for a source that stamps its blocks: a block that arrived at arrivalSec (its last sample) and lasts blockSec starts
// at arrivalSec - blockSec; it is clean when that start is at or after retuneStartSec + settleSec.
inline bool blockIsClean(double arrivalSec, double blockSec, double retuneStartSec, double settleSec) {
    return arrivalSec - blockSec >= retuneStartSec + settleSec - 1e-9;
}

// Number of leading blocks (arrivals in order) to discard.
inline size_t blocksToDiscard(const double* arrivalSec, size_t n, double blockSec, double retuneStartSec, double settleSec) {
    size_t k = 0;
    while (k < n && !blockIsClean(arrivalSec[k], blockSec, retuneStartSec, settleSec)) k++;
    return k;
}

}  // namespace sweep
}  // namespace dect2
