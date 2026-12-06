// 多人关联：只使用位置与尺度做短时关联，不做身份识别。
#pragma once

#include <vector>

#include "camera_mask/face_state.h"

namespace camera_mask {

struct AssociationParams {
  float gate_center_ratio = 1.2f;  // 允许的中心距离 / 平均脸宽
  float gate_scale_ratio = 2.5f;   // 允许的尺度比（1/gate ~ gate）
  int max_missed = 8;              // 连续丢失帧数上限
  double max_age_s = 0.6;          // 丢失后保留的最长时间
};

struct Track {
  int id = -1;
  FaceDetection det;
  double last_seen_s = 0.0;
  int missed = 0;  // 0 表示本帧有检测
  int hits = 0;
};

class FaceAssociator {
 public:
  explicit FaceAssociator(const AssociationParams& p = AssociationParams());
  void setParams(const AssociationParams& p) { p_ = p; }
  const AssociationParams& params() const { return p_; }
  void reset();

  // 输入本帧全部原始检测，输出当前轨迹（含本帧丢失的轨迹）。
  std::vector<Track> update(const std::vector<FaceDetection>& detections, double t);
  const std::vector<Track>& tracks() const { return tracks_; }

 private:
  AssociationParams p_;
  std::vector<Track> tracks_;
  int next_id_ = 1;
};

}  // namespace camera_mask
