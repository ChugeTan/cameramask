// 效果流水线（Windows / Android 共用）：
//   BGR 帧 -> YuNet 检测 -> 关联 + One Euro 滤波 -> 粒子模拟 -> RenderData
//   -> 平台层 GPU 绘制，或 CpuCompositor 参考合成
// 参数语义、一级倍率、预设与标定全部集中在这里，两端不再各自实现。
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "camera_mask/compositor.h"
#include "camera_mask/effect.h"
#include "camera_mask/noise.h"
#include "camera_mask/params.h"
#include "camera_mask/postfx.h"
#include "camera_mask/render_data.h"
#include "face_detector.h"
#include "face_tracker.h"
#include "onnx_yunet_detector.h"
#include "param_access.h"

namespace camera_mask_host {

struct PipelineConfig {
  // 模型：UTF-8 路径或内存（二选一）。
  std::string model_path;
  const void* model_data = nullptr;
  size_t model_size = 0;
  // 标定：路径或 JSON 文本（都为空时用默认常数）。
  std::string calibration_path;
  std::string calibration_json;
  // 噪声纹理：.gray 路径或内存（二选一）。
  std::string noise_path;
  const uint8_t* noise_data = nullptr;
  size_t noise_size = 0;
  // 参数与预设：路径或 JSON 文本（可选）。
  std::string params_path;
  std::string params_json;
  std::string presets_path;
  std::string presets_json;
  // 检测线程数（Android 上建议 2）。
  int intra_op_threads = 1;
};

struct FrameResult {
  bool masked = false;      // 本帧是否执行了遮蔽
  bool face_found = false;  // 是否有关联到的人脸
  int face_count = 0;
  int e0_particles = 0;
  int e1_particles = 0;
  double dt = 0.0;
  camera_mask::RenderData render;  // masked 为 false 时 valid = false
};

class EffectPipeline {
 public:
  EffectPipeline();
  ~EffectPipeline();

  bool init(const PipelineConfig& config, std::string* error);
  bool ready() const { return ready_; }
  void reset();  // 切换输入源时重置轨迹与粒子

  // 检测 + 关联 + 滤波 + 粒子 + RenderData。timestamp_s <= 0 时按 1/30 s 推进。
  FrameResult process(const uint8_t* bgr, int width, int height, int stride,
                      double timestamp_s);

  // CPU 参考合成（BGR8 -> BGR8，dst 不得与 src 重叠）。
  void renderCpu(const uint8_t* src, int width, int height, int src_stride, uint8_t* dst,
                 int dst_stride, const camera_mask::RenderData& rd,
                 camera_mask::RenderStats* stats = nullptr);

  // 监控后期（默认全关；原地修改 BGR8）。
  void applyPostFx(uint8_t* bgr, int width, int height, int stride, double t);

  // ---- 参数 ----
  void setSimple(const SimpleControls& simple);
  const SimpleControls& simple() const { return simple_; }
  const camera_mask::Params& baseParams() const { return base_params_; }
  const camera_mask::Params& effectiveParams() const { return params_; }
  bool setBaseParam(const std::string& name, double value);
  bool getBaseParam(const std::string& name, double* value) const;
  void setTintStrength(float strength);
  void setTintColor(const std::string& hex);
  void setHud(bool on);
  bool hud() const { return base_params_.hud; }
  bool applyPreset(const std::string& name, std::string* error);
  void resetParams();
  std::string exportParamsJson() const;
  bool importParamsJson(const std::string& text, std::string* error);
  bool loadPresetsJson(const std::string& text, std::string* error);
  bool loadPresetsFile(const std::string& path, std::string* error);
  const std::vector<std::pair<std::string, camera_mask::Params>>& presets() const {
    return presets_;
  }

  // ---- 遮蔽开关（隐私：录像与遮蔽都必须显式开启）----
  void setMaskEnabled(bool on);
  bool maskEnabled() const { return mask_enabled_; }

  // ---- 视频跟踪 ----
  // 开启后改为关键帧检测 + 帧间光流跟踪（视频导出用）；关闭时每帧检测。
  void setTracking(bool on);
  bool tracking() const { return tracking_; }
  int detectCount() const;

  // ---- 访问器 ----
  double time() const { return last_time_; }
  const camera_mask::NoiseTexture& noise() const { return noise_; }
  camera_mask::CameraMaskEffect* effect() { return effect_.get(); }
  const camera_mask::CameraMaskEffect* effect() const { return effect_.get(); }
  YunetDetector* detector() { return detector_.get(); }
  const std::string& lastError() const { return last_error_; }

 private:
  void applyEffective();

  bool ready_ = false;
  bool mask_enabled_ = true;
  SimpleControls simple_;
  camera_mask::Params base_params_;
  camera_mask::Params params_;
  camera_mask::NoiseTexture noise_;
  std::unique_ptr<YunetDetector> detector_;
  std::unique_ptr<FaceTracker> tracker_;
  bool tracking_ = false;
  std::unique_ptr<camera_mask::CameraMaskEffect> effect_;
  camera_mask::PostFx postfx_;
  std::vector<std::pair<std::string, camera_mask::Params>> presets_;
  std::vector<camera_mask::FaceDetection> dets_;
  std::vector<camera_mask::FaceState> faces_;
  double last_time_ = 0.0;
  std::string last_error_;
};

}  // namespace camera_mask_host
