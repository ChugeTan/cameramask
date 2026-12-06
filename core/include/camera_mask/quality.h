// 质量控制与降级状态。
// 冻结规格要求：默认观感不得因性能优化而改变，因此 allow_degrade 默认为 false，
// 控制器恒定返回 Full；只有平台层显式允许时才允许降低粒子密度。
#pragma once

#include <cstdint>

namespace camera_mask {

enum class QualityLevel : int { Full = 0, Reduced = 1, Minimal = 2 };

enum DegradeFlag : uint32_t {
  kDegradeNone = 0u,
  kDegradeFaceLost = 1u << 0,          // 本帧没有可用面部状态：遮蔽不生效
  kDegradeTrackingUnstable = 1u << 1,  // 轨迹丢失、处于滑行或保守覆盖
  kDegradeLowConfidence = 1u << 2,     // 检测置信度偏低
  kDegradeQualityReduced = 1u << 3,    // 质量档低于 Full
  kDegradeSourceUnavailable = 1u << 4, // 帧尺寸非法或来源不可用
};

struct QualityParams {
  bool allow_degrade = false;   // 默认关闭：保证冻结观感
  float target_frame_ms = 16.7f;
  float enter_ratio = 1.35f;    // EMA 帧耗时 > target × enter_ratio 持续 -> 降一档
  float exit_ratio = 1.05f;     // EMA 帧耗时 < target × exit_ratio 持续 -> 升一档
  int hysteresis_frames = 30;
  float reduced_particle_scale = 0.70f;
  float minimal_particle_scale = 0.45f;
  int max_tracks = 4;
  float low_confidence = 0.5f;
};

class QualityController {
 public:
  explicit QualityController(const QualityParams& p = QualityParams());

  void setParams(const QualityParams& p);
  const QualityParams& params() const { return p_; }
  void reset();

  void update(double frame_ms);

  QualityLevel level() const { return level_; }
  bool degraded() const { return level_ != QualityLevel::Full; }
  float particleScale() const;
  int maxTracks() const { return p_.max_tracks; }
  double emaFrameMs() const { return ema_ms_; }
  bool allowDegrade() const { return p_.allow_degrade; }

 private:
  QualityParams p_;
  QualityLevel level_ = QualityLevel::Full;
  double ema_ms_ = 0.0;
  bool has_ema_ = false;
  int over_count_ = 0;
  int under_count_ = 0;
};

}  // namespace camera_mask
