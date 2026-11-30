// Port of NeQuickG_JRC_geometry.c (EU JRC NeQuick-G reference, EUPL-1.2).
#include "nequickg_geometry.h"

#include <cmath>

namespace nequickg {

void angle_set(angle_t* pAngle, double angle_degree) {
  pAngle->degree = angle_degree;
  pAngle->rad = degree_to_rad(angle_degree);
  pAngle->sin = std::sin(pAngle->rad);
  pAngle->cos = std::cos(pAngle->rad);
}

void angle_set_fom_cos(angle_t* pAngle) {
  pAngle->sin = get_sin_from_cos(pAngle->cos);
  pAngle->rad = std::atan2(pAngle->sin, pAngle->cos);
  pAngle->degree = pAngle->rad * 180.0 / kPi;
}

}  // namespace nequickg
