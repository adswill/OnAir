// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GNSS velocity: weighted least squares on the Doppler range rates, see dect2/gnss/gnss_velocity.h.
#include "dect2/gnss/gnss_velocity.h"
#include <algorithm>
#include <cmath>

namespace dect2 {
namespace {

// Solves A x = b for a small symmetric positive matrix (n <= 5) by Gauss elimination with pivoting; also returns the inverse's diagonal in inv
bool solveSmall(int n, double A[5][5], const double b[5], double x[5], double inv[5][5]) {
    double M[5][10];
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) { M[i][j] = A[i][j]; M[i][n + j] = i == j ? 1.0 : 0.0; }
    }
    for (int c = 0; c < n; c++) {
        int p = c;
        for (int r = c + 1; r < n; r++) if (std::fabs(M[r][c]) > std::fabs(M[p][c])) p = r;
        if (std::fabs(M[p][c]) < 1e-12) return false;
        if (p != c) for (int j = 0; j < 2 * n; j++) std::swap(M[p][j], M[c][j]);
        const double d = M[c][c];
        for (int j = 0; j < 2 * n; j++) M[c][j] /= d;
        for (int r = 0; r < n; r++) {
            if (r == c) continue;
            const double f = M[r][c];
            if (f == 0) continue;
            for (int j = 0; j < 2 * n; j++) M[r][j] -= f * M[c][j];
        }
    }
    for (int i = 0; i < n; i++) {
        x[i] = 0;
        for (int j = 0; j < n; j++) { inv[i][j] = M[i][n + j]; x[i] += M[i][n + j] * b[j]; }
    }
    return true;
}

} // namespace

GnssVelocity gnssVelocitySolve(const std::vector<GnssRangeRateRow>& rows, double latDeg, double lonDeg, double dropMps) {
    GnssVelocity out;
    const size_t N = rows.size();
    out.used.assign(N, 0);
    out.residual.assign(N, 0.0);
    std::vector<char> on(N, 1);
    for (int pass = 0; pass < 12; pass++) {
        // unknowns: vx vy vz and one drift per group that has a row left
        int gcol[2] = {-1, -1};
        int nu = 3, nOn = 0;
        for (size_t i = 0; i < N; i++) if (on[i]) { nOn++; if (gcol[rows[i].group] < 0) gcol[rows[i].group] = nu++; }
        if (nOn < nu + 0 || nOn < 4) return out;
        double A[5][5] = {}, b[5] = {};
        for (size_t i = 0; i < N; i++) {
            if (!on[i]) continue;
            const GnssRangeRateRow& r = rows[i];
            // rr - u.vSat = -u.v + drift
            double h[5] = {-r.u[0], -r.u[1], -r.u[2], 0, 0};
            h[gcol[r.group]] = 1.0;
            const double y = r.rangeRate - (r.u[0] * r.satVel[0] + r.u[1] * r.satVel[1] + r.u[2] * r.satVel[2]);
            const double w = r.weight > 1e-6 ? r.weight : 1e-6;
            for (int a = 0; a < nu; a++) { b[a] += w * h[a] * y; for (int c = 0; c < nu; c++) A[a][c] += w * h[a] * h[c]; }
        }
        double x[5], inv[5][5];
        if (!solveSmall(nu, A, b, x, inv)) return out;
        // residuals; the worst one above the limit goes
        double worst = 0, ss = 0;
        int wi = -1, cnt = 0;
        for (size_t i = 0; i < N; i++) {
            if (!on[i]) { out.residual[i] = 0; continue; }
            const GnssRangeRateRow& r = rows[i];
            const double y = r.rangeRate - (r.u[0] * r.satVel[0] + r.u[1] * r.satVel[1] + r.u[2] * r.satVel[2]);
            const double model = -(r.u[0] * x[0] + r.u[1] * x[1] + r.u[2] * x[2]) + x[gcol[r.group]];
            const double res = y - model;
            out.residual[i] = res;
            ss += res * res; cnt++;
            if (std::fabs(res) > worst) { worst = std::fabs(res); wi = (int)i; }
        }
        // a satellite can only be judged when there is redundancy left (more rows than unknowns)
        if (worst > dropMps && cnt > nu && wi >= 0) { on[(size_t)wi] = 0; continue; }
        for (int k = 0; k < 3; k++) out.ecef[k] = x[k];
        for (int g = 0; g < 2; g++) if (gcol[g] >= 0) { out.drift[g] = x[gcol[g]]; out.groupUsed[g] = true; }
        out.nUsed = cnt;
        for (size_t i = 0; i < N; i++) out.used[i] = on[i];
        out.rmsResidual = cnt ? std::sqrt(ss / cnt) : 0;
        const double la = latDeg * 3.14159265358979323846 / 180.0, lo = lonDeg * 3.14159265358979323846 / 180.0;
        const double sl = std::sin(la), cl = std::cos(la), so = std::sin(lo), co = std::cos(lo);
        const double e = -so * x[0] + co * x[1];
        const double n = -sl * co * x[0] - sl * so * x[1] + cl * x[2];
        const double u = cl * co * x[0] + cl * so * x[1] + sl * x[2];
        out.enu[0] = e; out.enu[1] = n; out.enu[2] = u;
        out.speedMps = std::sqrt(e * e + n * n);
        out.courseDeg = out.speedMps > 0.05 ? std::fmod(std::atan2(e, n) * 180.0 / 3.14159265358979323846 + 360.0, 360.0) : 0.0;
        out.vertSpeedMps = u;
        // horizontal 1-sigma: weighted residual scatter (the weights are relative) times the covariance of the east and north components
        const double s2 = cnt > nu ? ss / (double)(cnt - nu) : ss;
        double vx = 0;
        const double ve[3] = {-so, co, 0}, vn[3] = {-sl * co, -sl * so, cl};
        for (int a = 0; a < 3; a++) for (int c = 0; c < 3; c++) vx += (ve[a] * ve[c] + vn[a] * vn[c]) * inv[a][c];
        out.sigmaEnuMps = std::sqrt(std::max(0.0, vx * s2));
        out.ok = true;
        return out;
    }
    return out;
}

} // namespace dect2
