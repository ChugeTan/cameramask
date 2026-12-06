// 参数访问与一级倍率映射（Windows / Android 共用，保证两端参数语义一致）。
//
// 两级面板：
//   一级“简单调节”= 倍率（strength / coverage / block / density / cctv）+ 遮蔽不透明度；
//   二级“专业参数”= 直接编辑基准值，实际生效值 = 基准 × 一级倍率。
#pragma once

#include <string>
#include <vector>

#include "camera_mask/params.h"

namespace camera_mask_host {

// 一级“简单调节”倍率（与 windows_viewer 的映射一致）。
struct SimpleControls {
  float strength = 1.0f;  // -> distortion_multiplier, e0_max_alpha
  float coverage = 1.0f;  // -> e0_box_*, e1_box_*
  float block = 1.0f;     // -> e0_size_scale, e1_size_scale
  float density = 1.0f;   // -> e0_max_particles, e1_max_particles, e1_birth_rate
  float cctv = 0.0f;      // -> 监控后期参数上限
};

// 一级倍率与监控感映射（与 windows_viewer/app.py 一致）。
// 监控感为 0 时保留基准的监控后期参数，使二级面板的对应滑块生效。
void applySimple(const camera_mask::Params& base, const SimpleControls& s,
                 camera_mask::Params& out);

// 按字段名读写参数；未知字段返回 false。
bool getParamField(const camera_mask::Params& p, const std::string& name, double* value);
bool setParamField(camera_mask::Params& p, const std::string& name, double value);

// 滑块描述（平台层据此生成控件）。
struct SliderSpec {
  const char* group;  // 二级面板分组标题；一级面板为空
  const char* label;
  const char* field;
  float lo;
  float hi;
  float res;
  bool is_int;
};

// 一级滑块（6 项）：strength / coverage / block / density / tint_strength / cctv。
const std::vector<SliderSpec>& simpleSliderSpecs();
// 二级滑块（37 项，5 组）。
const std::vector<SliderSpec>& expertSliderSpecs();

}  // namespace camera_mask_host
