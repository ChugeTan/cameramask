// 输入帧包与面部状态。
// 输入：帧时间戳、相机参数、人脸关键点与位姿；输出：滤波后的头部中心、尺度与欧拉角。
#pragma once

#include <vector>

#include "camera_mask/one_euro.h"
#include "camera_mask/types.h"

namespace camera_mask {

struct CameraIntrinsics {
  bool valid = false;
  float fx = 0.f;
  float fy = 0.f;
  float cx = 0.f;
  float cy = 0.f;
  int width = 0;
  int height = 0;
};

// 平台层（MediaPipe / ONNX Runtime）给出的原始检测。
struct FaceDetection {
  bool found = false;
  float cx = 0.f;         // 面部中心（像素）
  float cy = 0.f;
  float width_px = 0.f;   // 左右脸颊关键点距离（像素）
  float height_px = 0.f;  // 头顶到下巴距离（像素）
  float yaw = 0.f;        // 弧度
  float pitch = 0.f;
  float roll = 0.f;
  float score = 1.f;
  std::vector<Vec3> landmarks;  // 可选：归一化关键点（x、y ∈ [0,1]）
  bool has_matrix = false;
  float matrix[16] = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
};

struct FramePacket {
  double timestamp_s = 0.0;
  int width = 0;
  int height = 0;
  CameraIntrinsics intrinsics;         // 可选
  std::vector<FaceDetection> faces;    // 本帧全部原始检测
};

// 与 windows_viewer/tracker.py 一致：m 为行主序 4×4 面部变换矩阵。
void eulerFromMatrix(const float m[16], float& yaw, float& pitch, float& roll);

// 与 tracker.py 一致：使用关键点 234 / 454（左右脸颊）与 10 / 152（头顶、下巴）。
FaceDetection detectionFromLandmarks(const std::vector<Vec3>& landmarks, int frame_w, int frame_h);

// 由面部变换矩阵推导欧拉角；中心与尺度由调用方给出。
FaceDetection detectionFromMatrix(const float m[16], float cx, float cy, float width_px,
                                  float height_px);

// 滤波后的面部状态：效果只依赖这些量。
struct FaceState {
  int track_id = -1;
  bool found = false;
  float cx = 0.f;
  float cy = 0.f;
  float width_px = 0.f;
  float height_px = 0.f;
  float yaw = 0.f;
  float pitch = 0.f;
  float roll = 0.f;
  float px_per_m = 0.f;  // 像素/米 = 脸宽像素 / face_width_m
};

struct FilterParams {
  float min_cutoff_pos = 1.5f;    // tracker.py: cx/cy -> OneEuro(1.5, 0.02)
  float beta_pos = 0.02f;
  float min_cutoff_scale = 1.0f;  // tracker.py: w    -> OneEuro(1.0, 0.01)
  float beta_scale = 0.01f;
  float min_cutoff_rot = 1.0f;    // tracker.py: 欧拉角 -> OneEuro(1.0, 0.02)
  float beta_rot = 0.02f;
  float d_cutoff = 1.0f;
};

class FaceStateFilter {
 public:
  explicit FaceStateFilter(const FilterParams& p = FilterParams());
  void setParams(const FilterParams& p);
  void reset();
  FaceState update(const FaceDetection& det, double t, float face_width_m, int track_id = -1);

 private:
  void applyParams();

  FilterParams p_;
  OneEuroFilter cx_;
  OneEuroFilter cy_;
  OneEuroFilter w_;
  OneEuroFilter yaw_;
  OneEuroFilter pitch_;
  OneEuroFilter roll_;
};

}  // namespace camera_mask
