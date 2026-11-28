// CMMB (GY/T 220.1-2006): what the pilots of a slot say. The transmission indication information
// (5.5.1, Table 6) and the noise of the channel.
//
// The chain reads the transmission indication information to know where the byte interleaver block
// starts, the receiver reads it for the slot number of the telemetry, so both live here.
#pragma once
#include "dect2/cmmb/cmmb_defs.h"

#include <cmath>
#include <vector>

namespace dect2::cmmb {

// The nearest scattered pilot of every carrier: the scattered pilots only depend on the parity of
// the symbol number, so the table is built once.
struct NearestScattered {
    int pos[2][3076];
    NearestScattered() {
        for (int par = 0; par < 2; par++) {
            std::vector<int> sp;
            for (int i = 0; i < 3076; i++)
                if (isScatteredPilot(par, i)) sp.push_back(i);
            for (int i = 0; i < 3076; i++) {
                int best = sp.empty() ? 0 : sp[0], bd = 1 << 30;
                for (int p : sp) {
                    const int d = p > i ? p - i : i - p;
                    if (d < bd) { bd = d; best = p; }
                }
                pos[par][i] = best;
            }
        }
    }
};
inline const NearestScattered& nearestScattered() {
    static const NearestScattered n;
    return n;
}

// The transmission indication information (5.5.1, Table 6): the sixteen pilots of every bit, the
// value of the bit read from the BPSK constellation. The scattered pilots carry 1+0j, so they are
// the channel: a pilot is derotated with the gain of its nearest scattered pilot before its sign is
// read, otherwise an echo would turn the bits into noise.
inline bool slotTxInfo(const cf32* carriers, TxInfo& out) {
    const Geometry& g = geometry();
    const std::vector<int>& pos = txInfoPilotPositions();
    if (pos.size() < 64) return false;
    const NearestScattered& near = nearestScattered();
    double acc[16] = {0.0};
    for (int s = 0; s < g.symbols; s++) {
        const cf32* c = carriers + (size_t)s * (size_t)g.validCarriers;
        const int par = s & 1;
        for (int b = 0; b < 16; b++) {
            for (int k = 0; k < 4; k++) {
                const int m = pos[(size_t)(b * 4 + k)];
                const cf32 gain = c[(size_t)near.pos[par][m]];
                const float mag2 = std::norm(gain);
                if (mag2 < 1e-12f) continue;
                const cf32 val = c[(size_t)m] * std::conj(gain);
                acc[b] += (double)(val.real() / mag2);
            }
        }
    }
    bool bits[16];
    // the pilots are BPSK mapped: the bit 0 is (1/sqrt2)(1+j), the bit 1 its opposite
    for (int b = 0; b < 16; b++) bits[b] = acc[b] < 0;
    out = decodeTxInfo(bits);
    return true;
}

// The gain of the channel from the scattered pilots (5.5.2): they carry 1 + 0j, so their mean is
// the gain. The constellation of 5.4 has unit mean power and the front end hands the carriers over
// with the scale of its transform, so the carriers have to be scaled with this gain before they are
// demapped.
inline cf32 slotGain(const cf32* carriers) {
    const Geometry& g = geometry();
    cf32 acc(0.0f, 0.0f);
    int n = 0;
    for (int s = 0; s < g.symbols; s++) {
        const cf32* c = carriers + (size_t)s * (size_t)g.validCarriers;
        for (int i = 0; i < g.validCarriers; i++) {
            if (!isScatteredPilot(s, i)) continue;
            acc += c[i];
            n++;
        }
    }
    if (!n) return cf32(1.0f, 0.0f);
    return acc / (float)n;
}

// The noise variance from the scattered pilots (5.5.2): they carry 1 + 0j, so the spread of their
// values around that point is the noise power of one carrier, in the scale of the constellation.
inline float slotNoiseVariance(const cf32* carriers, cf32 gain) {
    const Geometry& g = geometry();
    if (std::abs(gain) < 1e-12f) return 1.0f;
    const cf32 inv = cf32(gain.real() / std::norm(gain), -gain.imag() / std::norm(gain));
    double acc = 0;
    int n = 0;
    for (int s = 0; s < g.symbols; s++) {
        const cf32* c = carriers + (size_t)s * (size_t)g.validCarriers;
        for (int i = 0; i < g.validCarriers; i++) {
            if (!isScatteredPilot(s, i)) continue;
            const cf32 v = c[i] * inv;
            const float dr = v.real() - 1.0f, di = v.imag();
            acc += (double)dr * dr + (double)di * di;
            n++;
        }
    }
    return n > 0 ? (float)(acc / (double)n) : 1.0f;
}

} // namespace dect2::cmmb
