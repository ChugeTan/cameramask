// 监控后期（示意实现，非游戏原版后处理链；默认全部关闭）。
// 对应 windows_viewer/postfx.py：撕裂 -> 色差 -> 扫描线 -> 噪点 -> 暗角。
// HUD 文字与图形由平台层绘制，核心不包含字体渲染。
#pragma once

#include <cstdint>
#include <vector>

#include "camera_mask/params.h"

namespace camera_mask {

class PostFx {
 public:
  // bgr 为 BGR8 缓冲，原地修改。
  void apply(uint8_t* bgr, int w, int h, int stride, const Params& p, double t);

 private:
  void ensureNoiseField(int w, int h);

  std::vector<float> noise_field_;
  int field_w_ = 0;
  int field_h_ = 0;
};

// 便捷入口：使用进程内单例（单线程使用）。
void applyPostFx(uint8_t* bgr, int w, int h, int stride, const Params& p, double t);

}  // namespace camera_mask
