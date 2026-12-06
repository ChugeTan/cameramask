// GPU 遮蔽渲染：按 RenderData 在 D3D11 上完成块状压暗、屏幕空间位移与色调覆盖。
//
// 与 CPU 参考合成器（core/compositor.cpp）处理顺序一致：
//   1) 发射器 0：噪声 subUV alpha 的块状压暗（块颜色 = 色调 × tint_strength）
//   2) 发射器 1：按粒子 alpha 揭示的位移场（后绘制的粒子覆盖前者，cover 取最大值）
//   3) 全屏合成：按位移场重采样（双线性 + 边缘反射），再按 cover × 噪声掩码叠加色调
//
// 不支持的特性（block_px 量化、lines_distortion）会返回 false，由调用方回退到 CPU 路径。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <windows.h>

#include "camera_mask/noise.h"
#include "camera_mask/params.h"
#include "camera_mask/render_data.h"

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace camera_mask_win {

class GpuMaskRenderer {
 public:
  GpuMaskRenderer();
  ~GpuMaskRenderer();

  GpuMaskRenderer(const GpuMaskRenderer&) = delete;
  GpuMaskRenderer& operator=(const GpuMaskRenderer&) = delete;

  bool init(ID3D11Device* device, ID3D11DeviceContext* context, std::string* error);
  void shutdown();
  bool valid() const { return impl_ != nullptr && ready_; }

  // 输入源帧（BGRA8），输出合成结果（BGRA8，stride = width * 4）。
  // 返回 false 表示不支持当前参数或渲染失败，调用方应回退到 CPU 合成。
  bool render(const uint8_t* src_bgra, int width, int height, int stride,
              const camera_mask::RenderData& rd, const camera_mask::NoiseTexture& noise,
              const camera_mask::Params& params, std::vector<uint8_t>& out_bgra,
              std::string* error);

 private:
  struct Impl;
  Impl* impl_ = nullptr;
  bool ready_ = false;
};

}  // namespace camera_mask_win
