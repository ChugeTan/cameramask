// 视频人脸跟踪：关键帧检测 + 帧间光流跟踪。
//
// 逐帧检测在全分辨率下是导出耗时的大头（1080p 实测占原生耗时的 3/4）。
// 视频帧间人脸位移很小，因此每隔 keyframe_interval 帧才跑一次检测，
// 其余帧只对上一帧的 5 个关键点做 Lucas–Kanade 光流跟踪，
// 再用相似变换（旋转 + 等比缩放 + 平移）更新包围盒，输出与检测同一口径的 FaceDetection。
// 跟踪失败（前后向不一致、尺度突变、出画）时立即回退为整帧检测，不牺牲遮蔽正确性。
#pragma once

#include <cstdint>
#include <vector>

#include "onnx_yunet_detector.h"

namespace camera_mask_host {

struct FaceTrackOptions {
  int keyframe_interval = 5;  // 两次检测之间最多间隔的帧数（1 = 每帧检测，等价于关闭）
  int window_radius = 4;       // LK 窗口半宽（像素）
  int iterations = 10;         // LK 迭代上限
  float fb_threshold = 1.0f;   // 前后向一致性阈值（像素）
  float min_scale = 0.8f;      // 单帧允许的尺度变化范围
  float max_scale = 1.25f;
};

class FaceTracker {
 public:
  explicit FaceTracker(const FaceTrackOptions& options = FaceTrackOptions());
  void setOptions(const FaceTrackOptions& options) { opt_ = options; }

  void reset();

  // 输入本帧 BGR；关键帧（间隔到 / 跟踪失败 / 尺寸变化）调用检测器，其余帧只做光流跟踪。
  // out 为本帧的人脸（跟踪帧为跟踪结果），口径与逐帧检测一致。
  void update(YunetDetector* detector, const uint8_t* bgr, int width, int height, int stride,
              std::vector<camera_mask::FaceDetection>& out);

  int frameCount() const { return frame_count_; }
  int detectCount() const { return detect_count_; }

 private:
  struct Track {
    YunetDetector::RawFace raw;  // 上一帧的包围盒与 5 点
    float vel[10] = {0.f};       // 5 点的帧间速度（像素/帧），作为 LK 初值
    // 上一帧中关键点附近的 BGR 片段（光流用），只存人脸局部，不复制整帧。
    std::vector<uint8_t> roi;
    int roi_x = 0;
    int roi_y = 0;
    int roi_w = 0;
    int roi_h = 0;
  };

  bool trackAll(const uint8_t* bgr, int width, int height, int stride);
  void detectAll(YunetDetector* detector, const uint8_t* bgr, int width, int height, int stride);
  void grabRoi(Track& track, const uint8_t* bgr, int width, int height, int stride);

  FaceTrackOptions opt_;
  std::vector<Track> tracks_;
  int last_w_ = 0;
  int last_h_ = 0;
  int last_stride_ = 0;
  bool has_frame_ = false;
  int since_detect_ = 0;
  int frame_count_ = 0;
  int detect_count_ = 0;
};

}  // namespace camera_mask_host
