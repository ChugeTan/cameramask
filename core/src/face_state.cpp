#include "camera_mask/face_state.h"

#include <algorithm>
#include <cmath>

namespace camera_mask {
namespace {

constexpr int kLeftCheek = 234;
constexpr int kRightCheek = 454;
constexpr int kTop = 10;
constexpr int kChin = 152;

}  // namespace

void eulerFromMatrix(const float m[16], float& yaw, float& pitch, float& roll) {
  // 行主序：r[row][col] = m[row * 4 + col]
  const double r02 = m[0 * 4 + 2];
  const double r22 = m[2 * 4 + 2];
  const double r12 = m[1 * 4 + 2];
  const double r10 = m[1 * 4 + 0];
  const double r11 = m[1 * 4 + 1];
  yaw = static_cast<float>(std::atan2(r02, r22));
  double s = r12;
  s = std::max(-1.0, std::min(1.0, s));
  pitch = static_cast<float>(-std::asin(s));
  roll = static_cast<float>(std::atan2(r10, r11));
}

FaceDetection detectionFromLandmarks(const std::vector<Vec3>& landmarks, int frame_w, int frame_h) {
  FaceDetection det;
  const int need = std::max(std::max(kLeftCheek, kRightCheek), std::max(kTop, kChin)) + 1;
  if (static_cast<int>(landmarks.size()) < need || frame_w <= 0 || frame_h <= 0) return det;

  auto px = [&](int idx) {
    return Vec3{landmarks[static_cast<size_t>(idx)].x * static_cast<float>(frame_w),
                landmarks[static_cast<size_t>(idx)].y * static_cast<float>(frame_h), 0.f};
  };
  const Vec3 left = px(kLeftCheek);
  const Vec3 right = px(kRightCheek);
  const Vec3 top = px(kTop);
  const Vec3 chin = px(kChin);

  det.width_px = std::hypot(right.x - left.x, right.y - left.y);
  det.height_px = std::hypot(chin.x - top.x, chin.y - top.y);
  det.cx = (left.x + right.x) * 0.5f;
  det.cy = (top.y + chin.y) * 0.5f;
  det.found = det.width_px > 0.f;
  det.landmarks = landmarks;
  return det;
}

FaceDetection detectionFromMatrix(const float m[16], float cx, float cy, float width_px,
                                  float height_px) {
  FaceDetection det;
  det.found = width_px > 0.f;
  det.cx = cx;
  det.cy = cy;
  det.width_px = width_px;
  det.height_px = height_px;
  det.has_matrix = true;
  for (int i = 0; i < 16; ++i) det.matrix[i] = m[i];
  eulerFromMatrix(m, det.yaw, det.pitch, det.roll);
  return det;
}

FaceStateFilter::FaceStateFilter(const FilterParams& p) : p_(p) { applyParams(); }

void FaceStateFilter::setParams(const FilterParams& p) {
  p_ = p;
  applyParams();
}

void FaceStateFilter::applyParams() {
  cx_.setParams(p_.min_cutoff_pos, p_.beta_pos, p_.d_cutoff);
  cy_.setParams(p_.min_cutoff_pos, p_.beta_pos, p_.d_cutoff);
  w_.setParams(p_.min_cutoff_scale, p_.beta_scale, p_.d_cutoff);
  yaw_.setParams(p_.min_cutoff_rot, p_.beta_rot, p_.d_cutoff);
  pitch_.setParams(p_.min_cutoff_rot, p_.beta_rot, p_.d_cutoff);
  roll_.setParams(p_.min_cutoff_rot, p_.beta_rot, p_.d_cutoff);
}

void FaceStateFilter::reset() {
  cx_.reset();
  cy_.reset();
  w_.reset();
  yaw_.reset();
  pitch_.reset();
  roll_.reset();
}

FaceState FaceStateFilter::update(const FaceDetection& det, double t, float face_width_m,
                                  int track_id) {
  FaceState s;
  s.track_id = track_id;
  if (!det.found) return s;
  s.found = true;
  s.cx = static_cast<float>(cx_(det.cx, t));
  s.cy = static_cast<float>(cy_(det.cy, t));
  s.width_px = static_cast<float>(w_(det.width_px, t));
  s.height_px = det.height_px;  // tracker.py 不滤波高度
  s.yaw = static_cast<float>(yaw_(det.yaw, t));
  s.pitch = static_cast<float>(pitch_(det.pitch, t));
  s.roll = static_cast<float>(roll_(det.roll, t));
  const double fw = face_width_m > 1e-6f ? static_cast<double>(face_width_m) : 1e-6;
  s.px_per_m = static_cast<float>(static_cast<double>(s.width_px) / fw);
  return s;
}

}  // namespace camera_mask
