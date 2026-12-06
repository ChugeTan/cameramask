// 参数结构：字段与 spec/default_params.json、spec/presets.json 一一对应。
// 视觉参数已冻结（spec/visual_spec_v1.md），核心不得擅自改动默认值。
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "camera_mask/types.h"

namespace camera_mask {

struct Params {
  // ---------- 色调 ----------
  std::string tint_color = "#C9973A";
  float tint_strength = 0.0f;  // 0 = 透明观感（黑色压暗 + 位移失真）

  // ---------- 发射器 0：块状遮挡 ----------
  bool e0_enabled = true;
  int e0_max_particles = 20;
  float e0_emitter_duration = 1.0f;
  Curve e0_birth_curve = {
      {0.0f, 78.8702393f},      {0.063228f, 93.9698944f}, {0.182969f, 34.9725494f},
      {0.279478f, 70.7804565f}, {0.477637f, 64.7716522f}, {0.673765f, 13.6929426f},
      {0.789577f, 81.7050323f}, {0.914637f, 54.8233757f},
  };
  float e0_life_min = 0.15f;
  float e0_life_max = 0.30f;
  float e0_size_min = 0.01f;
  float e0_size_max = 0.12f;
  float e0_size_scale = 0.30f;
  float e0_box_x = 0.18f;
  float e0_box_y = 0.20f;
  float e0_box_z = 0.18f;
  int e0_subuv = 13;
  int e0_frame_max = 15;
  float e0_max_alpha = 1.5f;
  float e0_no_alpha_on_texture = 0.609272f;
  float e0_alpha_exponent = 5.0f;

  // ---------- 发射器 1：屏幕空间失真 ----------
  bool e1_enabled = true;
  int e1_max_particles = 210;
  float e1_birth_rate = 150.0f;
  float e1_emitter_duration = 1.0f;
  float e1_life_min = 1.0f;
  float e1_life_max = 1.5f;
  float e1_size_min_x = 0.01f;
  float e1_size_max_x = 0.10f;
  float e1_size_min_y = 0.01f;
  float e1_size_max_y = 0.30f;
  float e1_size_scale = 0.50f;
  float e1_box_x = 0.16f;
  float e1_box_y = 0.18f;
  float e1_box_z = 0.18f;
  Curve e1_alpha_curve = {{0.0f, 0.0f}, {0.039982f, 1.0f}, {1.0f, 0.0f}};

  // ---------- 材质 cyberspace_teleport_glitch 实例参数 ----------
  float distortion_multiplier = 0.20f;
  float distortion_size = 4.0f;
  float sampled_distort_size_x = 0.10f;
  float sampled_distort_size_y = 0.10f;
  float lines_size = 500.0f;
  float lines_distortion = 0.0f;
  float use_reveal_mask = 1.0f;
  int block_px = 0;  // 额外参数：位移场块量化，0 = 关闭

  // ---------- 挂载 ----------
  float head_offset_x = 0.0f;
  float head_offset_y = 0.02f;
  float head_offset_z = 0.0f;
  float face_width_m = 0.15f;

  // ---------- 监控后期（默认全关） ----------
  float scanline = 0.0f;
  float chroma = 0.0f;
  float noise = 0.0f;
  float vignette = 0.0f;
  float tear = 0.0f;
  bool hud = false;
};

// 冻结默认值（与 spec/default_params.json 的 params 段一致）。
Params defaultParams();

// 解析参数 JSON：
//   - 顶层含 "params" 对象时读取该对象（spec/default_params.json 格式）；
//   - 否则把顶层对象当作参数（windows_viewer 导出格式）。
bool parseParamsJson(const std::string& text, Params& out, std::string* error = nullptr);

// 解析 presets.json：返回 (预设名, 参数) 列表，顺序与文件一致。
bool parsePresetsJson(const std::string& text,
                      std::vector<std::pair<std::string, Params>>& out,
                      std::string* error = nullptr);

// 序列化为扁平参数对象（可被 windows_viewer/params.py::EffectParams.from_json 读取）。
std::string serializeParamsJson(const Params& p, bool pretty = true);

// 范围检查；只拒绝会导致实现失效的取值，不改变任何默认值。
bool validateParams(const Params& p, std::string* error = nullptr);

bool operator==(const Params& a, const Params& b);
inline bool operator!=(const Params& a, const Params& b) { return !(a == b); }

// "#RRGGBB" -> 0..255；非法输入回退到 #C9973A。
void parseHexColor(const std::string& hex, float& r, float& g, float& b);

}  // namespace camera_mask
