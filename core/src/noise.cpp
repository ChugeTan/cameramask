#include "camera_mask/noise.h"

#include <algorithm>
#include <cmath>

namespace camera_mask {

NoiseTexture::NoiseTexture(int width, int height, std::vector<float> data)
    : width_(width), height_(height), data_(std::move(data)) {}

NoiseTexture NoiseTexture::fromGray8(const uint8_t* data, int width, int height, int stride) {
  NoiseTexture n;
  if (!data || width <= 0 || height <= 0) return n;
  const int step = stride > 0 ? stride : width;
  n.width_ = width;
  n.height_ = height;
  n.data_.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
  for (int y = 0; y < height; ++y) {
    const uint8_t* row = data + static_cast<size_t>(y) * static_cast<size_t>(step);
    for (int x = 0; x < width; ++x) {
      n.data_[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] =
          static_cast<float>(row[x]) * (1.0f / 255.0f);
    }
  }
  return n;
}

bool NoiseTexture::valid() const {
  return width_ > 0 && height_ > 0 &&
         data_.size() == static_cast<size_t>(width_) * static_cast<size_t>(height_);
}

float NoiseTexture::at(int x, int y) const {
  if (x < 0 || y < 0 || x >= width_ || y >= height_) return 0.f;
  return data_[static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x)];
}

void NoiseTexture::cell(int frame, int subuv, std::vector<float>& out, int& cell_w,
                        int& cell_h) const {
  if (!valid()) {
    out.clear();
    cell_w = 0;
    cell_h = 0;
    return;
  }
  if (subuv < 1) subuv = 1;
  if (frame < 0) frame = 0;
  int ch = std::max(1, height_ / subuv);
  int cw = std::max(1, width_ / subuv);
  const int fy = frame / subuv;
  const int fx = frame % subuv;
  int y0 = fy * ch;
  int x0 = fx * cw;
  int y1 = std::min(height_, y0 + ch);
  int x1 = std::min(width_, x0 + cw);
  if (y1 <= y0 || x1 <= x0) {
    // 与参考实现一致：越界时回退到图集左上角单元。
    y0 = 0;
    x0 = 0;
    y1 = std::min(height_, ch);
    x1 = std::min(width_, cw);
  }
  cell_w = x1 - x0;
  cell_h = y1 - y0;
  out.resize(static_cast<size_t>(cell_w) * static_cast<size_t>(cell_h));
  for (int y = 0; y < cell_h; ++y) {
    const float* src = data_.data() + static_cast<size_t>(y0 + y) * static_cast<size_t>(width_) +
                       static_cast<size_t>(x0);
    std::copy(src, src + cell_w, out.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(y) * cell_w));
  }
}

void areaResize(const std::vector<float>& src, int sw, int sh, int dw, int dh,
                std::vector<float>& dst) {
  dst.assign(static_cast<size_t>(dw) * static_cast<size_t>(dh), 0.f);
  if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
  const float sx = static_cast<float>(sw) / static_cast<float>(dw);
  const float sy = static_cast<float>(sh) / static_cast<float>(dh);
  for (int y = 0; y < dh; ++y) {
    const float y0 = static_cast<float>(y) * sy;
    const float y1 = static_cast<float>(y + 1) * sy;
    const int iy0 = std::max(0, static_cast<int>(std::floor(y0)));
    const int iy1 = std::min(sh - 1, static_cast<int>(std::ceil(y1)) - 1);
    for (int x = 0; x < dw; ++x) {
      const float x0 = static_cast<float>(x) * sx;
      const float x1 = static_cast<float>(x + 1) * sx;
      const int ix0 = std::max(0, static_cast<int>(std::floor(x0)));
      const int ix1 = std::min(sw - 1, static_cast<int>(std::ceil(x1)) - 1);
      double sum = 0.0;
      double wsum = 0.0;
      for (int yy = iy0; yy <= iy1; ++yy) {
        const float wy = std::min(y1, static_cast<float>(yy + 1)) - std::max(y0, static_cast<float>(yy));
        if (wy <= 0.f) continue;
        for (int xx = ix0; xx <= ix1; ++xx) {
          const float wx = std::min(x1, static_cast<float>(xx + 1)) - std::max(x0, static_cast<float>(xx));
          if (wx <= 0.f) continue;
          const double w = static_cast<double>(wx) * static_cast<double>(wy);
          sum += static_cast<double>(src[static_cast<size_t>(yy) * static_cast<size_t>(sw) +
                                         static_cast<size_t>(xx)]) * w;
          wsum += w;
        }
      }
      dst[static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)] =
          wsum > 0.0 ? static_cast<float>(sum / wsum) : 0.f;
    }
  }
}

void NoiseTexture::fields(int w, int h, float tile, std::vector<float>& fx,
                          std::vector<float>& fy) const {
  fx.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0.5f);
  fy.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0.5f);
  if (!valid() || w <= 0 || h <= 0) return;

  const double t = tile > 1e-3f ? static_cast<double>(tile) : 1e-3;
  const int tw = std::max(2, static_cast<int>(std::lround(static_cast<double>(w) / t)));
  const int th = std::max(2, static_cast<int>(std::lround(static_cast<double>(h) / t)));

  std::vector<float> small;
  areaResize(data_, width_, height_, tw, th, small);

  // 转置后缩放，对应参考实现里的 self.noise.T。
  std::vector<float> transposed(static_cast<size_t>(width_) * static_cast<size_t>(height_));
  for (int y = 0; y < height_; ++y) {
    for (int x = 0; x < width_; ++x) {
      transposed[static_cast<size_t>(x) * static_cast<size_t>(height_) + static_cast<size_t>(y)] =
          data_[static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x)];
    }
  }
  std::vector<float> small_t;
  areaResize(transposed, height_, width_, tw, th, small_t);

  for (int y = 0; y < h; ++y) {
    const int sy = y % th;
    for (int x = 0; x < w; ++x) {
      const int sx = x % tw;
      fx[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] =
          small[static_cast<size_t>(sy) * static_cast<size_t>(tw) + static_cast<size_t>(sx)];
      fy[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] =
          small_t[static_cast<size_t>(sy) * static_cast<size_t>(tw) + static_cast<size_t>(sx)];
    }
  }
}

}  // namespace camera_mask
