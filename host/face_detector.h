// 人脸检测后端接口（跨平台宿主：Windows / Android 共用）。
//
// 核心只需要：面部中心、脸宽（像素）、脸高（像素）与 yaw/pitch/roll。
// 冻结观感依赖“脸宽 = 脸颊到脸颊距离”换算像素/米（spec/visual_spec_v1.md 第 3 节），
// 因此不同检测后端必须把各自的测量量标定到同一口径。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "camera_mask/face_state.h"

namespace camera_mask_host {

// YuNet 测量量 -> MediaPipe 口径的标定常数。
// 全部以“脸宽”或无量纲比例表示，便于在不同分辨率下复用。
struct DetectorCalibration {
  // 脸宽（脸颊到脸颊）= width_from_bbox * 包围盒宽 + width_from_iod * 眼距
  float width_from_bbox = 0.90f;
  float width_from_iod = 0.0f;
  // 面部中心相对包围盒中心的偏移（单位：包围盒宽/高）
  float center_x_offset = 0.0f;
  float center_y_offset = 0.0f;
  // 脸高（头顶到下巴）= height_from_bbox * 包围盒高
  float height_from_bbox = 1.0f;
  // 姿态：符号与增益（由 5 点几何估计后校正到 MediaPipe 口径）
  float yaw_sign = 1.0f;
  float yaw_gain = 1.0f;
  float pitch_sign = 1.0f;
  float pitch_gain = 1.0f;
  float roll_sign = 1.0f;
  float roll_gain = 1.0f;
  // 5 点姿态估计的形状常数
  float pitch_ratio_neutral = 1.0f;  // 正面时 (鼻-眼距) / (嘴-鼻距)
  float yaw_iod_scale = 1.0f;        // 鼻尖水平偏移 / 眼距 的缩放

  // 从 JSON 读取；缺省字段保持默认值。
  bool loadFromJson(const std::string& path, std::string* error = nullptr);
  bool loadFromJsonText(const std::string& text, std::string* error = nullptr);
};

class FaceDetector {
 public:
  virtual ~FaceDetector() = default;

  // 输入 BGR8 帧；输出本帧全部检测（按置信度降序）。
  virtual bool detect(const uint8_t* bgr, int width, int height, int stride,
                      std::vector<camera_mask::FaceDetection>& out) = 0;

  virtual const char* name() const = 0;
};

}  // namespace camera_mask_host
