// CPU 参考合成器：按 RenderData 把遮蔽效果合成到 BGR8 帧上。
// 与 windows_viewer/effect.py::render 的处理顺序一致：
//   1) 发射器 0：噪声 alpha 的块状压暗（块颜色 = 色调 × tint_strength）
//   2) 发射器 1：屏幕空间位移（按粒子 alpha 揭示）+ 可选色调覆盖
// 平台层默认用 GPU 绘制同一份 RenderData；本类用于离线回归与单元测试。
#pragma once

#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#include "camera_mask/noise.h"
#include "camera_mask/render_data.h"

namespace camera_mask {

struct RenderStats {
  RectI region;
  int e0_quads = 0;
  int e1_quads = 0;
  double cover_area = 0.0;  // 发射器 1 覆盖（alpha > 0）的像素数
  double mean_disp = 0.0;   // 覆盖区内位移模长均值（像素）
  double max_disp = 0.0;
};

class CpuCompositor {
 public:
  explicit CpuCompositor(const NoiseTexture& noise);

  void setNoise(const NoiseTexture& noise);
  void clearCaches();

  // src / dst 为 BGR8 缓冲，dst 不得与 src 重叠；stride 为每行字节数。
  void render(const uint8_t* src, int w, int h, int src_stride, const RenderData& rd,
              uint8_t* dst, int dst_stride, RenderStats* stats = nullptr);

 private:
  struct Cell {
    std::vector<float> data;
    int w = 0;
    int h = 0;
  };

  const Cell& cell(int frame, int subuv);
  void ensureFields(int w, int h, float tile);

  NoiseTexture noise_;
  std::map<std::pair<int, int>, Cell> cells_;
  int field_w_ = 0;
  int field_h_ = 0;
  float field_tile_ = -1.f;
  std::vector<float> fx_;
  std::vector<float> fy_;
  std::vector<float> alpha_;
  std::vector<float> tmp_a_;
  std::vector<float> tmp_b_;
  std::vector<float> cover_;
  std::vector<float> disp_x_;
  std::vector<float> disp_y_;
  std::vector<uint8_t> sub_;
};

}  // namespace camera_mask
