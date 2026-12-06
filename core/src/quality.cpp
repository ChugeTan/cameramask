#include "camera_mask/quality.h"

#include <algorithm>

namespace camera_mask {

QualityController::QualityController(const QualityParams& p) : p_(p) {}

void QualityController::setParams(const QualityParams& p) {
  p_ = p;
  if (!p_.allow_degrade) {
    level_ = QualityLevel::Full;
    over_count_ = 0;
    under_count_ = 0;
  }
}

void QualityController::reset() {
  level_ = QualityLevel::Full;
  ema_ms_ = 0.0;
  has_ema_ = false;
  over_count_ = 0;
  under_count_ = 0;
}

void QualityController::update(double frame_ms) {
  if (frame_ms <= 0.0) return;
  if (!has_ema_) {
    ema_ms_ = frame_ms;
    has_ema_ = true;
  } else {
    ema_ms_ = 0.9 * ema_ms_ + 0.1 * frame_ms;
  }
  if (!p_.allow_degrade) {
    level_ = QualityLevel::Full;
    return;
  }
  const double target = p_.target_frame_ms > 0.f ? static_cast<double>(p_.target_frame_ms) : 16.7;
  const int hyst = std::max(1, p_.hysteresis_frames);
  if (ema_ms_ > target * static_cast<double>(p_.enter_ratio)) {
    ++over_count_;
    under_count_ = 0;
    if (over_count_ >= hyst && level_ != QualityLevel::Minimal) {
      level_ = static_cast<QualityLevel>(static_cast<int>(level_) + 1);
      over_count_ = 0;
    }
  } else if (ema_ms_ < target * static_cast<double>(p_.exit_ratio)) {
    ++under_count_;
    over_count_ = 0;
    if (under_count_ >= hyst && level_ != QualityLevel::Full) {
      level_ = static_cast<QualityLevel>(static_cast<int>(level_) - 1);
      under_count_ = 0;
    }
  } else {
    over_count_ = 0;
    under_count_ = 0;
  }
}

float QualityController::particleScale() const {
  switch (level_) {
    case QualityLevel::Full: return 1.0f;
    case QualityLevel::Reduced: return p_.reduced_particle_scale;
    case QualityLevel::Minimal: return p_.minimal_particle_scale;
  }
  return 1.0f;
}

}  // namespace camera_mask
