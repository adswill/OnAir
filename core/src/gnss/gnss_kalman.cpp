// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "gnss_kalman.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace dect2 {

namespace {
constexpr double kC = 299792458.0;
constexpr double kOmegaE = 7.2921151467e-5;
constexpr double kStaticAcc = 0.02, kMovingAcc = 3.0;     // process noise, m/s^2 (1 sigma)
constexpr double kPrInflate = 3.0;                        // the Hatch-smoothed ranges are correlated over the window: their variance counts this much more
constexpr double kRrSigma = 0.05;                         // m/s at weight 1
constexpr double kBiasVar = 9.0;                          // m^2: the clock biases start every epoch from the least-squares ones
constexpr double kDriftQ = 0.5;                           // (m/s)^2 per s
}

void GnssKalman::initFrom(const GnssKfIn& in) {
    std::memset(P_, 0, sizeof P_);
    for (int a = 0; a < 3; a++) { x_[a] = in.lsX[a]; x_[3 + a] = in.haveVel ? in.lsVel[a] : 0.0; acc_[a] = 0; P_[a * N + a] = 25.0; P_[(3 + a) * N + 3 + a] = in.haveVel ? 0.25 : 100.0; }
    for (int s = 0; s < 4; s++) { x_[6 + s] = in.lsBias[s]; P_[(6 + s) * N + 6 + s] = kBiasVar; }
    for (int g = 0; g < 2; g++) { x_[10 + g] = 0; P_[(10 + g) * N + 10 + g] = 1e4; }
    t_ = in.t; valid_ = true; far_ = 0; nis_ = 0; wasMov_ = false;
    for (int a = 0; a < 3; a++) prevV_[a] = x_[3 + a];
}

// one scalar measurement: innovation nu, row h of the state, variance r
bool GnssKalman::scalar(const double* h, double nu, double r) {
    double PH[N];
    double S = r;
    for (int i = 0; i < N; i++) { double s = 0; for (int j = 0; j < N; j++) s += P_[i * N + j] * h[j]; PH[i] = s; S += h[i] * s; }
    if (!(S > 0)) return false;
    double K[N];
    for (int i = 0; i < N; i++) { K[i] = PH[i] / S; x_[i] += K[i] * nu; }
    for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) P_[i * N + j] -= K[i] * PH[j];
    for (int i = 0; i < N; i++) for (int j = i + 1; j < N; j++) { const double m = 0.5 * (P_[i * N + j] + P_[j * N + i]); P_[i * N + j] = P_[j * N + i] = m; }
    return true;
}

bool GnssKalman::update(const GnssKfIn& in, GnssKfOut& out) {
    const double dt = in.t - t_;
    if (!valid_ || dt <= 0 || dt > 10.0) { initFrom(in); }
    else {
        const double d[3] = {x_[0] - in.lsX[0], x_[1] - in.lsX[1], x_[2] - in.lsX[2]};
        if (std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) > 50.0) far_++; else far_ = 0;
        if (far_ >= 3) { initFrom(in); }
    }
    const bool fresh = (t_ == in.t);
    // mode: the Doppler speed says moving, or the position innovations have been too large for the static model
    if (in.haveVel && in.plainSpeed > std::max(0.4, 3.0 * in.velSigma)) hold_ = 6;
    else if (hold_ > 0) hold_--;
    if (nis_ >= 2) hold_ = std::max(hold_, 6);
    const bool mov = hold_ > 0;
    if (mov && !wasMov_ && in.haveVel) {           // standing still has held the velocity at zero: it restarts from the Doppler one
        for (int a = 0; a < 3; a++) {
            x_[3 + a] = in.lsVel[a]; prevV_[a] = in.lsVel[a]; acc_[a] = 0;
            for (int j = 0; j < N; j++) { P_[(3 + a) * N + j] = 0; P_[j * N + 3 + a] = 0; }
            P_[(3 + a) * N + 3 + a] = 0.25;
        }
    }
    wasMov_ = mov;
    if (!fresh) {
        const double q = (mov ? kMovingAcc : kStaticAcc) * (mov ? kMovingAcc : kStaticAcc);
        // constant velocity (plus the feed-forward acceleration when moving); white-noise acceleration
        for (int a = 0; a < 3; a++) {
            const double ac = mov ? acc_[a] : 0.0;
            x_[a] += x_[3 + a] * dt + 0.5 * ac * dt * dt;
            x_[3 + a] += ac * dt;
        }
        double F[N * N] = {}, T[N * N];
        for (int i = 0; i < N; i++) F[i * N + i] = 1.0;
        for (int a = 0; a < 3; a++) F[a * N + 3 + a] = dt;
        for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) { double s = 0; for (int k = 0; k < N; k++) s += F[i * N + k] * P_[k * N + j]; T[i * N + j] = s; }
        for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) { double s = 0; for (int k = 0; k < N; k++) s += T[i * N + k] * F[j * N + k]; P_[i * N + j] = s; }
        for (int a = 0; a < 3; a++) {
            P_[a * N + a] += q * dt * dt * dt / 3.0;
            P_[(3 + a) * N + 3 + a] += q * dt;
            P_[a * N + 3 + a] += q * dt * dt / 2.0; P_[(3 + a) * N + a] += q * dt * dt / 2.0;
        }
        for (int g = 0; g < 2; g++) P_[(10 + g) * N + 10 + g] += kDriftQ * dt;
        // the clock biases are the least-squares ones of this epoch with their own uncertainty
        for (int s = 0; s < 4; s++) {
            for (int j = 0; j < N; j++) { P_[(6 + s) * N + j] = 0; P_[j * N + 6 + s] = 0; }
            P_[(6 + s) * N + 6 + s] = kBiasVar;
            x_[6 + s] = in.lsBias[s];
        }
    }
    const double sigU = std::min(6.0, std::max(1.5, in.sigmaUere));
    // pseudorange rows: gate against the predicted position (clock biases at the least-squares values), then update one by one
    struct Row { double h[N]; double nu, r; };
    std::vector<Row> rows;
    double nisSum = 0; int nisN = 0;
    for (const GnssKfPr& p : in.pr) {
        if (p.sys < 0 || p.sys > 3) continue;
        double rng = 0, sx = 0, sy = 0, sz = 0;
        double dx = 0, dy = 0, dz = 0;
        for (int it = 0; it < 2; it++) {
            const double a = kOmegaE * (it == 0 ? 0.075 : rng / kC), ca = std::cos(a), sa = std::sin(a);
            sx = p.sat[0] * ca + p.sat[1] * sa; sy = -p.sat[0] * sa + p.sat[1] * ca; sz = p.sat[2];
            dx = sx - x_[0]; dy = sy - x_[1]; dz = sz - x_[2];
            rng = std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        Row r;
        std::memset(r.h, 0, sizeof r.h);
        r.h[0] = -dx / rng; r.h[1] = -dy / rng; r.h[2] = -dz / rng; r.h[6 + p.sys] = 1.0;
        r.nu = p.pr - (rng + x_[6 + p.sys]);
        r.r = (mov ? 0.5 : kPrInflate) * sigU * sigU / std::max(p.weight, 0.02);
        double vp = 0;
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) vp += r.h[i] * P_[i * N + j] * r.h[j];
        const double gate = std::max(30.0, 5.0 * std::sqrt(vp + r.r));
        if (std::fabs(r.nu) > gate) continue;
        nisSum += r.nu * r.nu / (vp + r.r); nisN++;
        rows.push_back(r);
    }
    if (nisN > 0 && !fresh) { if (nisSum / nisN > 4.0) nis_++; else nis_ = 0; }
    for (const Row& r : rows) {
        // re-linearise on the way: the state moved with the earlier rows
        scalar(r.h, r.nu, r.r);
    }
    // standing still: the velocity is zero (a pseudo-measurement), so noisy Doppler cannot walk the position
    // only when the Doppler speed says still (or there is no Doppler speed): a wrong zero would drag the fix with a weak sky or a drifting oscillator
    if (!mov && (!in.haveVel || in.plainSpeed < 0.25)) {
        const double sz = in.haveVel ? 0.02 : 0.1;
        for (int a = 0; a < 3; a++) { double h[N] = {}; h[3 + a] = 1.0; scalar(h, -x_[3 + a], sz * sz); }
    }
    // range-rate rows: rr = u . (vSat - vUser) + drift[group], measured at the middle of the epoch
    if (mov) for (const GnssRangeRateRow& w : in.rr) {
        double h[N] = {};
        double vm[3];
        for (int a = 0; a < 3; a++) vm[a] = x_[3 + a] - (mov ? 0.5 * dt * acc_[a] : 0.0);
        double mod = w.group > 0 ? x_[11] : x_[10];
        for (int a = 0; a < 3; a++) { h[3 + a] = -w.u[a]; mod += w.u[a] * (w.satVel[a] - vm[a]); }
        h[10 + (w.group > 0 ? 1 : 0)] = 1.0;
        const double nu = w.rangeRate - mod;
        const double r = kRrSigma * kRrSigma / std::max(w.weight, 0.02);
        // the drift of a group is only known after its first epoch: gate on a loose bound until then
        if (std::fabs(nu) > 5.0) continue;
        scalar(h, nu, r);
    }
    for (int a = 0; a < 3; a++) { out.x[a] = x_[a]; out.v[a] = x_[3 + a]; }
    // a thin sky (fewer than 6 ranges used): the filter has too little to improve on the least-squares fix, which it keeps; the state still runs on
    if (mov && rows.size() >= 6) for (int a = 0; a < 3; a++) out.x[a] = 0.5 * (out.x[a] + in.lsX[a]);
    if (rows.size() < 6) for (int a = 0; a < 3; a++) out.x[a] = in.lsX[a];
    // the acceleration for the next epoch's feed-forward: change of the filtered velocity over the epoch just closed
    if (!fresh && dt > 0.2) for (int a = 0; a < 3; a++) acc_[a] = 0.7 * (x_[3 + a] - prevV_[a]) / dt;
    for (int a = 0; a < 3; a++) prevV_[a] = x_[3 + a];
    t_ = in.t;
    return std::isfinite(out.x[0]) && std::isfinite(out.x[1]) && std::isfinite(out.x[2]);
}

} // namespace dect2
