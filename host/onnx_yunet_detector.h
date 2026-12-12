// YuNet 人脸检测（ONNX Runtime，CPU）。Windows 与 Android 共用同一份实现，
// 保证两端检测口径与解码逻辑完全一致。
//
// 模型：OpenCV Zoo face_detection_yunet_2026may.onnx（MIT），动态输入尺寸。
// 解码逻辑与 OpenCV objdetect::FaceDetectorYN 一致：
//   score = sqrt(clamp(cls) * clamp(obj))
//   cx = (c + bbox[0]) * stride，cy = (r + bbox[1]) * stride
//   w  = exp(bbox[2]) * stride，h = exp(bbox[3]) * stride
//   关键点 = (kps + (c, r)) * stride，顺序：右眼、左眼、鼻尖、右嘴角、左嘴角
// 输入为 BGR、0..255、无归一化；输入尺寸补齐到 32 的倍数（向右、向下补边）。
#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "face_detector.h"

namespace camera_mask_host {

struct YunetOptions {
  float score_threshold = 0.6f;
  float nms_threshold = 0.3f;
  int top_k = 5000;
  int intra_op_threads = 1;
};

class YunetDetector : public FaceDetector {
 public:
  // 模型来源：UTF-8 路径（读入内存后建会话，避免平台路径编码差异）或内存缓冲。
  YunetDetector(const std::string& model_path_utf8, const DetectorCalibration& calibration,
                const YunetOptions& options = YunetOptions());
  YunetDetector(const void* model_data, size_t model_size, const DetectorCalibration& calibration,
                const YunetOptions& options = YunetOptions());
#ifdef _WIN32
  // Windows 宿主沿用宽字符路径（保持既有调用不变）。
  YunetDetector(const std::wstring& model_path, const DetectorCalibration& calibration,
                const YunetOptions& options = YunetOptions());
#endif
  ~YunetDetector() override;

  bool valid() const;
  const std::string& lastError() const { return last_error_; }

  bool detect(const uint8_t* bgr, int width, int height, int stride,
              std::vector<camera_mask::FaceDetection>& out) override;
  const char* name() const override { return "YuNet (ONNX Runtime CPU)"; }

  const DetectorCalibration& calibration() const { return calibration_; }
  void setCalibration(const DetectorCalibration& c) { calibration_ = c; }

  // 最近一次检测的原始 YuNet 输出（包围盒 + 5 点 + 分数），供标定工具使用。
  struct RawFace {
    float x = 0.f;
    float y = 0.f;
    float w = 0.f;
    float h = 0.f;
    float kps[10] = {0.f};
    float score = 0.f;
  };
  const std::vector<RawFace>& lastRaw() const { return last_raw_; }

 private:
  struct Impl;
  void initSession();

  std::unique_ptr<Impl> impl_;
  DetectorCalibration calibration_;
  YunetOptions options_;
  std::string last_error_;
  std::vector<RawFace> last_raw_;
  std::vector<float> input_;
  // 会话创建前暂存模型数据（内存构造时使用）。
  std::vector<uint8_t> model_bytes_;
};

// 原始 YuNet 输出（包围盒 + 5 点 + 分数）-> 核心 FaceDetection（按标定换算脸宽/脸高/姿态）。
// 检测器与帧间跟踪共用同一份换算，保证跟踪帧与检测帧口径一致。
camera_mask::FaceDetection faceDetectionFromRaw(const YunetDetector::RawFace& raw,
                                                const DetectorCalibration& calibration);

}  // namespace camera_mask_host
