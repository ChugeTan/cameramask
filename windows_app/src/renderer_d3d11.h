// D3D11 呈现：把 CPU 合成的 BGRA 帧上传为纹理并按原比例显示。
#pragma once

#include <cstdint>
#include <string>

#include <windows.h>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace camera_mask_win {

class D3dRenderer {
 public:
  D3dRenderer();
  ~D3dRenderer();

  D3dRenderer(const D3dRenderer&) = delete;
  D3dRenderer& operator=(const D3dRenderer&) = delete;

  bool init(HWND hwnd, int width, int height, std::string* error = nullptr);
  void shutdown();

  // 上传并显示一帧；设备丢失时返回 false 并置 deviceLost()。
  bool present(const uint8_t* bgra, int width, int height, int stride,
               std::string* error = nullptr);

  // 窗口尺寸变化。
  bool resize(int width, int height, std::string* error = nullptr);

  // 设备丢失后重建。
  bool recreate(std::string* error = nullptr);

  // 故障注入：模拟图形设备丢失（下一帧 present 失败并触发重建）。
  void simulateDeviceLost() { device_lost_ = true; }

  bool deviceLost() const { return device_lost_; }
  int width() const { return width_; }
  int height() const { return height_; }

  // 供 GPU 遮蔽渲染复用设备（调用方不得在 renderer 销毁后继续使用）。
  ID3D11Device* device() const;
  ID3D11DeviceContext* context() const;

 private:
  struct Impl;
  Impl* impl_ = nullptr;
  HWND hwnd_ = nullptr;
  int width_ = 0;
  int height_ = 0;
  bool device_lost_ = false;
};

}  // namespace camera_mask_win
