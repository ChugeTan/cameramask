// 渲染数据输出：平台层（GLES / D3D11）按此绘制，CPU 参考合成器也按此绘制。
// 冻结规格为 2D 屏幕空间效果，因此不输出法线、高度与深度。
#pragma once

#include <cstdint>
#include <vector>

#include "camera_mask/quality.h"
#include "camera_mask/types.h"

namespace camera_mask {

struct BillboardQuad {
  uint8_t emitter = 0;   // 0 = 块状遮挡，1 = 屏幕空间失真揭示
  int track_id = -1;
  float x0 = 0.f;        // 屏幕矩形（像素，已裁剪到画面内）
  float y0 = 0.f;
  float x1 = 0.f;
  float y1 = 0.f;
  int frame = 0;         // 发射器 0：subUV 帧号
  float alpha = 1.f;     // 发射器 1：揭示 alpha（已乘 use_reveal_mask）
  float seed = 0.f;      // 发射器 1：位移种子
};

struct RenderData {
  bool valid = false;
  int width = 0;
  int height = 0;
  std::vector<BillboardQuad> quads;
  RectI region;  // 全部四边形的并集包围盒

  // 失真通道参数（GPU 端按 tile 采样噪声纹理）
  float distortion_tile_px = 4.f;
  float distortion_strength_x = 0.f;
  float distortion_strength_y = 0.f;
  float use_reveal_mask = 1.f;
  int block_px = 0;
  float lines_distortion = 0.f;
  float lines_size = 0.f;

  // 发射器 0 的 alpha 参数
  int e0_subuv = 13;
  float e0_threshold = 0.f;
  float e0_alpha_exponent = 1.f;
  float e0_max_alpha = 1.f;

  // 色调
  float tint_r = 0.f;  // 0..255
  float tint_g = 0.f;
  float tint_b = 0.f;
  float tint_strength = 0.f;

  // 统计与状态
  int e0_quads = 0;
  int e1_quads = 0;
  QualityLevel quality = QualityLevel::Full;
  uint32_t degrade = kDegradeNone;
};

}  // namespace camera_mask
