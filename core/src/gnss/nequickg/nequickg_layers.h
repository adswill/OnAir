// NeQuick-G layer parameters: foF2 / M(3000)F2 from the CCIR coefficients, foE, foF1,
// NmF2, hmF2, the thickness parameters and the Epstein layer amplitudes.
// Port of the EU JRC NeQuick-G reference (NeQuickG_JRC_iono_E_layer.c, _F1_layer.c,
// _F2_layer.c, _F2_layer_fourier_coefficients.c, _iono_profile.c), EUPL-1.2.
// Electron densities are in 1e11 m^-3, heights and thicknesses in km, frequencies in MHz.
#pragma once

#include "nequickg_geometry.h"
#include "nequickg_internal.h"

namespace nequickg {

constexpr std::size_t kF2FourierDegrees = 76;   // ITU_F2_COEFF_MAX_DEGREE
constexpr std::size_t kFm3FourierDegrees = 49;  // ITU_FM3_COEFF_MAX_DEGREE

struct layers_t {
  double foE = 0.0;
  double foF1 = 0.0;
  double foF2 = 0.0;
  double m3000F2 = 0.0;
  double NmE = 0.0;
  double NmF1 = 0.0;
  double NmF2 = 0.0;
  double hmE = 0.0;
  double hmF1 = 0.0;
  double hmF2 = 0.0;
  double B2bot = 0.0;
  double B1top = 0.0;
  double B1bot = 0.0;
  double BEtop = 0.0;
  double BEbot = 0.0;
  double ampE = 0.0;
  double ampF1 = 0.0;
  double ampF2 = 0.0;
};

// Returns false when month is outside 1..12 or the time is invalid.
// az is the effective ionisation level Az (sfu), utc in hours.
bool layers_compute(int month, double utc_hours, double az, const position_t* pPosition,
                    layers_t* pOut);

}  // namespace nequickg
