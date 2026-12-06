#include "camera_mask/mount.h"

#include <cmath>

namespace camera_mask {

void headRotation(float yaw, float pitch, float roll, float out[9]) {
  const double cy = std::cos(static_cast<double>(yaw));
  const double sy = std::sin(static_cast<double>(yaw));
  const double cp = std::cos(static_cast<double>(pitch));
  const double sp = std::sin(static_cast<double>(pitch));
  const double cr = std::cos(static_cast<double>(roll));
  const double sr = std::sin(static_cast<double>(roll));

  // Ry
  const double ry[9] = {cy, 0.0, sy, 0.0, 1.0, 0.0, -sy, 0.0, cy};
  // Rx
  const double rx[9] = {1.0, 0.0, 0.0, 0.0, cp, -sp, 0.0, sp, cp};
  // Rz
  const double rz[9] = {cr, -sr, 0.0, sr, cr, 0.0, 0.0, 0.0, 1.0};

  double rxy[9];
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      double s = 0.0;
      for (int k = 0; k < 3; ++k) s += rx[r * 3 + k] * ry[k * 3 + c];
      rxy[r * 3 + c] = s;
    }
  }
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      double s = 0.0;
      for (int k = 0; k < 3; ++k) s += rz[r * 3 + k] * rxy[k * 3 + c];
      out[r * 3 + c] = static_cast<float>(s);
    }
  }
}

Projected projectParticle(const Particle& q, const float rot[9], const Params& p, float cx,
                          float cy, float ppm) {
  const float lx = q.x + p.head_offset_x;
  const float ly = q.y + p.head_offset_y;
  const float lz = q.z + p.head_offset_z;
  const float vx = rot[0] * lx + rot[1] * ly + rot[2] * lz;
  const float vy = rot[3] * lx + rot[4] * ly + rot[5] * lz;
  const float vz = rot[6] * lx + rot[7] * ly + rot[8] * lz;
  float denom = 1.0f + vz * 0.6f;
  if (denom < 0.35f) denom = 0.35f;
  Projected out;
  out.persp = 1.0f / denom;
  out.sx = cx + vx * ppm * out.persp;
  out.sy = cy - vy * ppm * out.persp;
  return out;
}

}  // namespace camera_mask
