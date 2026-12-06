#include "camera_mask/types.h"

namespace camera_mask {

float curveValue(const Curve& points, float t) {
  if (points.empty()) return 1.0f;
  if (t <= points[0].t) return points[0].v;
  for (size_t i = 1; i < points.size(); ++i) {
    const CurvePoint& a = points[i - 1];
    const CurvePoint& b = points[i];
    if (t <= b.t) {
      if (b.t <= a.t) return b.v;
      const float k = (t - a.t) / (b.t - a.t);
      return a.v + (b.v - a.v) * k;
    }
  }
  return points.back().v;
}

}  // namespace camera_mask
