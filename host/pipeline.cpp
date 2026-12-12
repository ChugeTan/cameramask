#include "pipeline.h"

#include <algorithm>
#include <cmath>

#include "camera_mask/file_io.h"
#include "noise_io.h"

namespace camera_mask_host {
namespace {

bool loadText(const std::string& path, const std::string& json, std::string& out,
              std::string* error) {
  if (!json.empty()) {
    out = json;
    return true;
  }
  if (path.empty()) return false;
  return camera_mask::readTextFile(path, out, error);
}

}  // namespace

EffectPipeline::EffectPipeline() = default;
EffectPipeline::~EffectPipeline() = default;

bool EffectPipeline::init(const PipelineConfig& config, std::string* error) {
  ready_ = false;

  // 参数
  camera_mask::Params base = camera_mask::defaultParams();
  std::string text;
  if (loadText(config.params_path, config.params_json, text, error)) {
    std::string err;
    if (!camera_mask::parseParamsJson(text, base, &err)) {
      if (error) *error = "参数解析失败: " + err;
      return false;
    }
  }
  std::string verr;
  if (!camera_mask::validateParams(base, &verr)) {
    if (error) *error = "参数非法: " + verr;
    return false;
  }
  base_params_ = base;
  applySimple(base_params_, simple_, params_);

  // 检测器
  DetectorCalibration calibration;
  std::string cal_text;
  if (loadText(config.calibration_path, config.calibration_json, cal_text, error)) {
    std::string err;
    if (!calibration.loadFromJsonText(cal_text, &err)) {
      if (error) *error = "读取标定文件失败: " + err;
      return false;
    }
  }
  YunetOptions options;
  options.intra_op_threads = std::max(1, config.intra_op_threads);
  if (config.model_data && config.model_size > 0) {
    detector_.reset(new YunetDetector(config.model_data, config.model_size, calibration, options));
  } else {
    detector_.reset(new YunetDetector(config.model_path, calibration, options));
  }
  if (!detector_->valid()) {
    if (error) *error = "检测器初始化失败: " + detector_->lastError();
    return false;
  }
  tracker_.reset(new FaceTracker());

  // 噪声纹理与核心
  if (config.noise_data && config.noise_size > 0) {
    if (!loadNoiseFromGrayBytes(config.noise_data, config.noise_size, noise_, error)) return false;
  } else if (!loadNoiseFromGrayFile(config.noise_path, noise_, error)) {
    return false;
  }
  effect_.reset(new camera_mask::CameraMaskEffect(params_, noise_));
  effect_->privacy().setMaskingEnabled(mask_enabled_);

  // 预设（可选）
  presets_.clear();
  std::string presets_text;
  if (loadText(config.presets_path, config.presets_json, presets_text, error)) {
    std::string err;
    if (!loadPresetsJson(presets_text, &err)) {
      if (error) *error = "预设解析失败: " + err;
      return false;
    }
  }

  last_time_ = 0.0;
  ready_ = true;
  return true;
}

void EffectPipeline::reset() {
  if (effect_) effect_->reset();
  if (tracker_) tracker_->reset();
  last_time_ = 0.0;
}

void EffectPipeline::applyEffective() {
  applySimple(base_params_, simple_, params_);
  if (effect_) effect_->setParams(params_);
}

FrameResult EffectPipeline::process(const uint8_t* bgr, int width, int height, int stride,
                                    double timestamp_s) {
  FrameResult result;
  if (!ready_ || !bgr || width <= 0 || height <= 0 || stride < width * 3) return result;

  dets_.clear();
  if (tracking_ && tracker_) {
    tracker_->update(detector_.get(), bgr, width, height, stride, dets_);
  } else if (detector_) {
    detector_->detect(bgr, width, height, stride, dets_);
  }

  // 时间基准：使用采集时间戳；异常时回退到 1/30 s。
  double dt = 1.0 / 30.0;
  if (last_time_ > 0.0 && timestamp_s > last_time_) dt = timestamp_s - last_time_;
  dt = std::min(0.1, std::max(1e-3, dt));
  last_time_ = timestamp_s > 0.0 ? timestamp_s : last_time_ + dt;
  result.dt = dt;

  camera_mask::FramePacket packet;
  packet.timestamp_s = last_time_;
  packet.width = width;
  packet.height = height;
  packet.faces = dets_;

  if (mask_enabled_ && effect_) {
    effect_->privacy().setMaskingEnabled(true);
    faces_ = effect_->updateFaces(packet);
    effect_->step(dt);
    result.render = effect_->buildRenderData(packet, faces_);
    result.masked = true;
    result.face_count = static_cast<int>(faces_.size());
    result.face_found = !faces_.empty();
  } else if (effect_) {
    effect_->privacy().setMaskingEnabled(false);
    effect_->step(dt);
  }
  if (effect_) {
    result.e0_particles = effect_->e0ParticleCount();
    result.e1_particles = effect_->e1ParticleCount();
  }
  return result;
}

void EffectPipeline::renderCpu(const uint8_t* src, int width, int height, int src_stride,
                               uint8_t* dst, int dst_stride, const camera_mask::RenderData& rd,
                               camera_mask::RenderStats* stats) {
  if (!effect_ || !src || !dst) return;
  effect_->compositor().render(src, width, height, src_stride, rd, dst, dst_stride, stats);
}

void EffectPipeline::applyPostFx(uint8_t* bgr, int width, int height, int stride, double t) {
  if (!bgr) return;
  postfx_.apply(bgr, width, height, stride, params_, t);
}

void EffectPipeline::setSimple(const SimpleControls& simple) {
  simple_ = simple;
  applyEffective();
}

bool EffectPipeline::setBaseParam(const std::string& name, double value) {
  if (!setParamField(base_params_, name, value)) return false;
  applyEffective();
  return true;
}

bool EffectPipeline::getBaseParam(const std::string& name, double* value) const {
  return getParamField(base_params_, name, value);
}

void EffectPipeline::setTintStrength(float strength) {
  base_params_.tint_strength = strength;
  applyEffective();
}

void EffectPipeline::setTintColor(const std::string& hex) {
  base_params_.tint_color = hex;
  applyEffective();
}

void EffectPipeline::setHud(bool on) {
  base_params_.hud = on;
  applyEffective();
}

bool EffectPipeline::applyPreset(const std::string& name, std::string* error) {
  for (const auto& kv : presets_) {
    if (kv.first != name) continue;
    base_params_ = kv.second;
    simple_ = SimpleControls();
    applyEffective();
    if (effect_) effect_->reset();
    return true;
  }
  if (error) *error = "找不到预设: " + name;
  return false;
}

void EffectPipeline::resetParams() {
  base_params_ = camera_mask::defaultParams();
  simple_ = SimpleControls();
  applyEffective();
  if (effect_) effect_->reset();
}

std::string EffectPipeline::exportParamsJson() const {
  return camera_mask::serializeParamsJson(params_, true);
}

bool EffectPipeline::importParamsJson(const std::string& text, std::string* error) {
  camera_mask::Params base = camera_mask::defaultParams();
  if (!camera_mask::parseParamsJson(text, base, error)) return false;
  std::string verr;
  if (!camera_mask::validateParams(base, &verr)) {
    if (error) *error = "参数非法: " + verr;
    return false;
  }
  base_params_ = base;
  applyEffective();
  if (effect_) effect_->reset();
  return true;
}

bool EffectPipeline::loadPresetsJson(const std::string& text, std::string* error) {
  std::vector<std::pair<std::string, camera_mask::Params>> presets;
  if (!camera_mask::parsePresetsJson(text, presets, error)) return false;
  presets_ = presets;
  return true;
}

bool EffectPipeline::loadPresetsFile(const std::string& path, std::string* error) {
  std::string text;
  if (!camera_mask::readTextFile(path, text, error)) return false;
  return loadPresetsJson(text, error);
}

void EffectPipeline::setMaskEnabled(bool on) {
  mask_enabled_ = on;
  if (effect_) effect_->privacy().setMaskingEnabled(on);
}

void EffectPipeline::setTracking(bool on) {
  tracking_ = on;
  if (tracker_) tracker_->reset();
}

int EffectPipeline::detectCount() const {
  return tracker_ ? tracker_->detectCount() : 0;
}

}  // namespace camera_mask_host
