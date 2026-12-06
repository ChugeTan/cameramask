#include "param_access.h"

#include <cmath>

namespace camera_mask_host {

void applySimple(const camera_mask::Params& base, const SimpleControls& s,
                 camera_mask::Params& out) {
  out = base;

  out.distortion_multiplier = base.distortion_multiplier * s.strength;
  out.e0_max_alpha = base.e0_max_alpha * s.strength;

  out.e0_box_x = base.e0_box_x * s.coverage;
  out.e0_box_y = base.e0_box_y * s.coverage;
  out.e0_box_z = base.e0_box_z * s.coverage;
  out.e1_box_x = base.e1_box_x * s.coverage;
  out.e1_box_y = base.e1_box_y * s.coverage;
  out.e1_box_z = base.e1_box_z * s.coverage;

  out.e0_size_scale = base.e0_size_scale * s.block;
  out.e1_size_scale = base.e1_size_scale * s.block;

  out.e0_max_particles =
      static_cast<int>(std::lround(static_cast<double>(base.e0_max_particles) * s.density));
  out.e1_max_particles =
      static_cast<int>(std::lround(static_cast<double>(base.e1_max_particles) * s.density));
  out.e1_birth_rate = base.e1_birth_rate * s.density;

  if (s.cctv > 0.f) {
    out.scanline = 0.55f * s.cctv;
    out.chroma = 2.5f * s.cctv;
    out.noise = 0.10f * s.cctv;
    out.vignette = 0.45f * s.cctv;
    out.tear = 0.20f * s.cctv;
  }
}

namespace {

bool isIntField(const std::string& name) {
  return name == "e0_max_particles" || name == "e1_max_particles" || name == "e0_subuv" ||
         name == "e0_frame_max" || name == "block_px";
}

// 整数字段先四舍五入再转换；浮点字段直接转换（显式转换，避免隐式窄化告警）。
template <typename T>
void assignField(T& dst, double value, bool as_int) {
  if (as_int) {
    dst = static_cast<T>(std::lround(value));
  } else {
    dst = static_cast<T>(value);
  }
}

}  // namespace

bool getParamField(const camera_mask::Params& p, const std::string& name, double* value) {
  bool found = false;
#define CM_GET_FIELD(f)                \
  if (name == #f) {                    \
    if (value) *value = static_cast<double>(p.f); \
    found = true;                      \
  }
  CM_GET_FIELD(e0_max_particles)
  CM_GET_FIELD(e0_size_scale)
  CM_GET_FIELD(e0_box_x)
  CM_GET_FIELD(e0_box_y)
  CM_GET_FIELD(e0_box_z)
  CM_GET_FIELD(e0_life_min)
  CM_GET_FIELD(e0_life_max)
  CM_GET_FIELD(e0_max_alpha)
  CM_GET_FIELD(e0_no_alpha_on_texture)
  CM_GET_FIELD(e0_alpha_exponent)
  CM_GET_FIELD(e0_subuv)
  CM_GET_FIELD(e0_frame_max)
  CM_GET_FIELD(e1_max_particles)
  CM_GET_FIELD(e1_birth_rate)
  CM_GET_FIELD(e1_size_scale)
  CM_GET_FIELD(e1_box_x)
  CM_GET_FIELD(e1_box_y)
  CM_GET_FIELD(e1_box_z)
  CM_GET_FIELD(e1_life_min)
  CM_GET_FIELD(e1_life_max)
  CM_GET_FIELD(distortion_multiplier)
  CM_GET_FIELD(distortion_size)
  CM_GET_FIELD(sampled_distort_size_x)
  CM_GET_FIELD(sampled_distort_size_y)
  CM_GET_FIELD(block_px)
  CM_GET_FIELD(lines_distortion)
  CM_GET_FIELD(lines_size)
  CM_GET_FIELD(use_reveal_mask)
  CM_GET_FIELD(head_offset_x)
  CM_GET_FIELD(head_offset_y)
  CM_GET_FIELD(head_offset_z)
  CM_GET_FIELD(face_width_m)
  CM_GET_FIELD(scanline)
  CM_GET_FIELD(chroma)
  CM_GET_FIELD(noise)
  CM_GET_FIELD(vignette)
  CM_GET_FIELD(tear)
#undef CM_GET_FIELD
  return found;
}

bool setParamField(camera_mask::Params& p, const std::string& name, double value) {
  const bool as_int = isIntField(name);
  bool applied = false;
#define CM_SET_FIELD(f)              \
  if (name == #f) {                  \
    assignField(p.f, value, as_int); \
    applied = true;                  \
  }
  CM_SET_FIELD(e0_max_particles)
  CM_SET_FIELD(e0_size_scale)
  CM_SET_FIELD(e0_box_x)
  CM_SET_FIELD(e0_box_y)
  CM_SET_FIELD(e0_box_z)
  CM_SET_FIELD(e0_life_min)
  CM_SET_FIELD(e0_life_max)
  CM_SET_FIELD(e0_max_alpha)
  CM_SET_FIELD(e0_no_alpha_on_texture)
  CM_SET_FIELD(e0_alpha_exponent)
  CM_SET_FIELD(e0_subuv)
  CM_SET_FIELD(e0_frame_max)
  CM_SET_FIELD(e1_max_particles)
  CM_SET_FIELD(e1_birth_rate)
  CM_SET_FIELD(e1_size_scale)
  CM_SET_FIELD(e1_box_x)
  CM_SET_FIELD(e1_box_y)
  CM_SET_FIELD(e1_box_z)
  CM_SET_FIELD(e1_life_min)
  CM_SET_FIELD(e1_life_max)
  CM_SET_FIELD(distortion_multiplier)
  CM_SET_FIELD(distortion_size)
  CM_SET_FIELD(sampled_distort_size_x)
  CM_SET_FIELD(sampled_distort_size_y)
  CM_SET_FIELD(block_px)
  CM_SET_FIELD(lines_distortion)
  CM_SET_FIELD(lines_size)
  CM_SET_FIELD(use_reveal_mask)
  CM_SET_FIELD(head_offset_x)
  CM_SET_FIELD(head_offset_y)
  CM_SET_FIELD(head_offset_z)
  CM_SET_FIELD(face_width_m)
  CM_SET_FIELD(scanline)
  CM_SET_FIELD(chroma)
  CM_SET_FIELD(noise)
  CM_SET_FIELD(vignette)
  CM_SET_FIELD(tear)
#undef CM_SET_FIELD
  return applied;
}

const std::vector<SliderSpec>& simpleSliderSpecs() {
  static const std::vector<SliderSpec> specs = {
      {"", "整体强度", "strength", 0.0f, 2.0f, 0.05f, false},
      {"", "覆盖范围", "coverage", 0.3f, 2.0f, 0.05f, false},
      {"", "块大小", "block", 0.3f, 3.0f, 0.05f, false},
      {"", "密度", "density", 0.2f, 2.0f, 0.05f, false},
      {"", "遮蔽不透明度", "tint_strength", 0.0f, 1.0f, 0.05f, false},
      {"", "监控感", "cctv", 0.0f, 1.0f, 0.05f, false},
  };
  return specs;
}

const std::vector<SliderSpec>& expertSliderSpecs() {
  static const std::vector<SliderSpec> specs = {
      {"发射器 0（块状遮挡）", "数量上限", "e0_max_particles", 0.f, 60.f, 1.f, true},
      {"发射器 0（块状遮挡）", "尺寸系数", "e0_size_scale", 0.05f, 2.f, 0.05f, false},
      {"发射器 0（块状遮挡）", "出生盒 X (m)", "e0_box_x", 0.02f, 1.f, 0.01f, false},
      {"发射器 0（块状遮挡）", "出生盒 Y (m)", "e0_box_y", 0.02f, 1.f, 0.01f, false},
      {"发射器 0（块状遮挡）", "出生盒 Z (m)", "e0_box_z", 0.02f, 1.f, 0.01f, false},
      {"发射器 0（块状遮挡）", "寿命下限 (s)", "e0_life_min", 0.02f, 1.5f, 0.01f, false},
      {"发射器 0（块状遮挡）", "寿命上限 (s)", "e0_life_max", 0.05f, 1.5f, 0.01f, false},
      {"发射器 0（块状遮挡）", "不透明度", "e0_max_alpha", 0.f, 3.f, 0.05f, false},
      {"发射器 0（块状遮挡）", "噪声阈值", "e0_no_alpha_on_texture", 0.f, 0.95f, 0.01f, false},
      {"发射器 0（块状遮挡）", "alpha 指数", "e0_alpha_exponent", 0.1f, 5.f, 0.1f, false},
      {"发射器 0（块状遮挡）", "subUV 网格", "e0_subuv", 1.f, 32.f, 1.f, true},
      {"发射器 0（块状遮挡）", "随机帧上限", "e0_frame_max", 0.f, 60.f, 1.f, true},

      {"发射器 1（屏幕空间失真）", "数量上限", "e1_max_particles", 0.f, 400.f, 1.f, true},
      {"发射器 1（屏幕空间失真）", "出生率 (/s)", "e1_birth_rate", 0.f, 400.f, 1.f, false},
      {"发射器 1（屏幕空间失真）", "尺寸系数", "e1_size_scale", 0.05f, 2.f, 0.05f, false},
      {"发射器 1（屏幕空间失真）", "出生盒 X (m)", "e1_box_x", 0.02f, 1.f, 0.01f, false},
      {"发射器 1（屏幕空间失真）", "出生盒 Y (m)", "e1_box_y", 0.02f, 1.f, 0.01f, false},
      {"发射器 1（屏幕空间失真）", "出生盒 Z (m)", "e1_box_z", 0.02f, 1.f, 0.01f, false},
      {"发射器 1（屏幕空间失真）", "寿命下限 (s)", "e1_life_min", 0.1f, 3.f, 0.05f, false},
      {"发射器 1（屏幕空间失真）", "寿命上限 (s)", "e1_life_max", 0.1f, 3.f, 0.05f, false},

      {"材质参数", "失真强度 DistortionMultiplier", "distortion_multiplier", 0.f, 1.f, 0.01f, false},
      {"材质参数", "失真平铺 DistortionSize", "distortion_size", 1.f, 16.f, 0.5f, false},
      {"材质参数", "采样尺寸 X", "sampled_distort_size_x", 0.f, 1.f, 0.01f, false},
      {"材质参数", "采样尺寸 Y", "sampled_distort_size_y", 0.f, 1.f, 0.01f, false},
      {"材质参数", "块量化 (px，0=关)", "block_px", 0.f, 64.f, 1.f, true},
      {"材质参数", "线条失真 LinesDistortion", "lines_distortion", 0.f, 1.f, 0.01f, false},
      {"材质参数", "线条高度 LinesSize (px)", "lines_size", 1.f, 800.f, 1.f, false},
      {"材质参数", "揭示遮罩 UseRevealMask", "use_reveal_mask", 0.f, 1.f, 0.05f, false},

      {"挂载", "头部偏移 X (m)", "head_offset_x", -0.2f, 0.2f, 0.005f, false},
      {"挂载", "头部偏移 Y (m)", "head_offset_y", -0.2f, 0.2f, 0.005f, false},
      {"挂载", "头部偏移 Z (m)", "head_offset_z", -0.2f, 0.2f, 0.005f, false},
      {"挂载", "脸宽假设 (m)", "face_width_m", 0.10f, 0.25f, 0.005f, false},

      {"监控后期", "扫描线", "scanline", 0.f, 1.f, 0.05f, false},
      {"监控后期", "色差 (px)", "chroma", 0.f, 12.f, 0.5f, false},
      {"监控后期", "噪点", "noise", 0.f, 1.f, 0.05f, false},
      {"监控后期", "暗角", "vignette", 0.f, 1.f, 0.05f, false},
      {"监控后期", "撕裂", "tear", 0.f, 1.f, 0.05f, false},
  };
  return specs;
}

}  // namespace camera_mask_host
