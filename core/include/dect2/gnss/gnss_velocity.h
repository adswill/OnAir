// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GNSS velocity from the Doppler of the tracked satellites (4.8 phase 1, part A).
// One row per satellite: the measured range rate (from the tracker's carrier Doppler), the unit line of sight and the satellite's velocity, all earth-fixed.
// Row model:  rr = u . (vSat - vUser) + drift[group]   (u points from the user to the satellite)
// The receiver's frequency error moves every carrier in proportion to its frequency (and a sample clock that is off moves each band by its own mixing
// offset), so there is one clock drift per carrier group (GPS / QZSS / Galileo E1 on one, BeiDou B1I on the other). GLONASS is left out: every channel has
// its own carrier and its own error.
// The rows are what the position/velocity filter of part B takes as its Doppler measurements (gnssVelocitySolve only reads them).
#pragma once
#include <vector>

namespace dect2 {

struct GnssRangeRateRow {
    int index = -1;              // the observation this row came from (index into the epoch's observations)
    int group = 0;               // carrier group: 0 GPS/QZSS/Galileo, 1 BeiDou
    double u[3] = {0, 0, 0};     // unit line of sight, user to satellite, earth-fixed
    double satVel[3] = {0, 0, 0};// satellite velocity, earth-fixed, m/s
    double rangeRate = 0;        // measured, m/s, positive when the range grows: -Doppler * c / f, with the receiver's frequency error still in it
    double weight = 1;           // 1 / variance factor from C/N0 and elevation
    double elDeg = 0, cn0 = 0;
};

struct GnssVelocity {
    bool ok = false;
    double ecef[3] = {0, 0, 0};  // m/s
    double enu[3] = {0, 0, 0};   // east, north, up, m/s
    double speedMps = 0;         // horizontal
    double courseDeg = 0;        // from north, clockwise, 0..360 (0 when nearly still)
    double vertSpeedMps = 0;     // up positive
    double drift[2] = {0, 0};    // receiver clock drift per carrier group, m/s (valid where groupUsed)
    bool groupUsed[2] = {false, false};
    int nUsed = 0;
    double rmsResidual = 0;      // m/s
    double sigmaEnuMps = 0;      // 1-sigma of the horizontal velocity, from the residual scatter and the geometry
    std::vector<char> used;      // per input row
    std::vector<double> residual;// per input row, m/s (0 when not used)
};

// Weighted least squares with outlier rejection (drops the largest residual above dropMps, one at a time). `latLonDeg` rotates the result to ENU.
GnssVelocity gnssVelocitySolve(const std::vector<GnssRangeRateRow>& rows, double latDeg, double lonDeg, double dropMps = 1.0);

} // namespace dect2
