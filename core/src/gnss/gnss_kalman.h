// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GNSS position/velocity Kalman filter (4.8 phase 1, part B). Takes the least-squares fix as its start and every epoch's pseudorange and
// range-rate rows as measurements. State: position (3), velocity (3), the receiver clock bias against each system (4, re-learned every epoch because
// the epoch's reference time is re-chosen each second), the clock drift per carrier group (2). Process noise follows a static / moving switch.
#pragma once
#include "dect2/gnss/gnss_velocity.h"
#include <vector>

namespace dect2 {

struct GnssKfPr {
    int sys = 0;                 // clock unknown (GnssGps, GnssGlonass, GnssBeidou, GnssGalileo)
    double sat[3] = {0, 0, 0};   // as GnssObs::sat
    double pr = 0;               // pseudorange less ionosphere and troposphere, m
    double weight = 1;           // as GnssObs::weight times the elevation factor
    double lsResidual = 0;
};

struct GnssKfIn {
    double t = 0;                // signal time of the epoch, s
    double lsX[3] = {0, 0, 0};   // the least-squares position
    double lsBias[4] = {0, 0, 0, 0};
    double sigmaUere = 1.5;      // measured scatter of the least-squares residuals, m
    bool haveVel = false;
    double lsVel[3] = {0, 0, 0}; // ECEF m/s of the Doppler solution
    double plainSpeed = 0;
    double velSigma = 0;         // the 1-sigma of that speed, m/s (0 when unknown)
    std::vector<GnssKfPr> pr;
    std::vector<GnssRangeRateRow> rr;
};

struct GnssKfOut {
    double x[3] = {0, 0, 0};
    double v[3] = {0, 0, 0};
};

class GnssKalman {
public:
    void reset() { valid_ = false; }
    bool update(const GnssKfIn& in, GnssKfOut& out);   // false: no filtered result this epoch (the caller keeps the least-squares one)
    bool moving() const { return hold_ > 0; }
private:
    static constexpr int N = 12;
    bool valid_ = false;
    double x_[N] = {};
    double P_[N * N] = {};
    double t_ = 0, acc_[3] = {0, 0, 0}, prevV_[3] = {0, 0, 0};
    bool wasMov_ = false;
    int hold_ = 0, far_ = 0, nis_ = 0;
    void initFrom(const GnssKfIn& in);
    bool scalar(const double* h, double nu, double r);
};

} // namespace dect2
