// 噪声纹理（fx_digital_noise_01_d）：subUV 单元与失真用的平铺噪声场。
// 纹理由平台层解码后以灰度缓冲传入，核心不依赖图像解码库。
#pragma once

#include <cstdint>
#include <vector>

namespace camera_mask {

class NoiseTexture {
 public:
  NoiseTexture() = default;
  NoiseTexture(int width, int height, std::vector<float> data);  // data 为 [0,1] 灰度

  static NoiseTexture fromGray8(const uint8_t* data, int width, int height, int stride = 0);

  bool valid() const;
  int width() const { return width_; }
  int height() const { return height_; }
  const std::vector<float>& data() const { return data_; }
  float at(int x, int y) const;

  // subUV 单元：对应 effect.py::_noise_cell（subuv×subuv 图集，取第 frame 帧）。
  void cell(int frame, int subuv, std::vector<float>& out, int& cell_w, int& cell_h) const;

  // 失真用的两张平铺噪声场：对应 effect.py::_noise_fields。
  void fields(int w, int h, float tile, std::vector<float>& fx, std::vector<float>& fy) const;

 private:
  int width_ = 0;
  int height_ = 0;
  std::vector<float> data_;
};

// 面积平均缩放（对应 cv2.INTER_AREA）。
void areaResize(const std::vector<float>& src, int sw, int sh, int dw, int dh,
                std::vector<float>& dst);

}  // namespace camera_mask
