// Satellite quality history over the last epochs: a satellite whose C/N0 fell, or whose residuals stay large, gets a lower weight in the fix.
#pragma once
#include <algorithm>
#include <cmath>

namespace dect2 {

struct SatQualityHistory {
    static constexpr int kN = 10;     // epochs kept (one a second)
    double cn0[kN] = {};              // dB-Hz per epoch
    double res[kN] = {};              // metres, the solver's residual per epoch (0 when left out)
    int count = 0, head = 0;

    void add(double cn0Dbhz, double residualM) {
        cn0[head] = cn0Dbhz;
        res[head] = residualM;
        head = (head + 1) % kN;
        if (count < kN) count++;
    }

    // Weight factor in (0, 1]: 1 while the satellite is steady. It drops when the latest C/N0 is more than 6 dB under the best of the
    // window, and again when the residual rms over the window is above 10 m.
    double factor() const {
        if (count < 2) return 1.0;
        double best = cn0[0], sq = 0;
        for (int i = 0; i < count; i++) {
            best = std::max(best, cn0[i]);
            sq += res[i] * res[i];
        }
        const int last = (head + kN - 1) % kN;
        const double rms = std::sqrt(sq / count);
        double f = 1.0;
        if (best - cn0[last] > 6.0) f *= 0.3;
        if (rms > 10.0) f *= 0.3;
        return f;
    }
};

} // namespace dect2
