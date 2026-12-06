#include "camera_mask/postfx.h"

#include <algorithm>
#include <cmath>

#include "camera_mask/particles.h"

namespace camera_mask {
namespace {

inline uint8_t scaleTrunc(uint8_t v, float k) {
  const float r = static_cast<float>(v) * k;
  return static_cast<uint8_t>(clampf(r, 0.f, 255.f));
}

void rollRow(uint8_t* row, int w, int shift, int channel) {
  if (shift == 0 || w <= 0) return;
  std::vector<uint8_t> tmp(static_cast<size_t>(w));
  for (int x = 0; x < w; ++x) {
    int src = (x - shift) % w;
    if (src < 0) src += w;
    tmp[static_cast<size_t>(x)] = row[static_cast<size_t>(src) * 3u + static_cast<size_t>(channel)];
  }
  for (int x = 0; x < w; ++x) {
    row[static_cast<size_t>(x) * 3u + static_cast<size_t>(channel)] = tmp[static_cast<size_t>(x)];
  }
}

}  // namespace

void PostFx::ensureNoiseField(int w, int h) {
  if (w == field_w_ && h == field_h_ &&
      noise_field_.size() == static_cast<size_t>(w) * static_cast<size_t>(h)) {
    return;
  }
  field_w_ = w;
  field_h_ = h;
  noise_field_.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0.f);
  Rng rng(12345);
  for (size_t i = 0; i < noise_field_.size(); i += 2) {
    float u1 = rng.uniform();
    if (u1 < 1e-7f) u1 = 1e-7f;
    const float u2 = rng.uniform();
    const float r = std::sqrt(-2.0f * std::log(u1));
    const float a = 6.28318530718f * u2;
    noise_field_[i] = r * std::cos(a);
    if (i + 1 < noise_field_.size()) noise_field_[i + 1] = r * std::sin(a);
  }
}

void PostFx::apply(uint8_t* bgr, int w, int h, int stride, const Params& p, double t) {
  if (!bgr || w <= 0 || h <= 0) return;

  // 1) 横向撕裂
  if (p.tear > 0.f) {
    Rng rng(static_cast<uint64_t>(static_cast<int64_t>(t * 8.0)) + 17ULL);
    const int bands = rng.uniformInt(1, 3);
    for (int i = 0; i < bands; ++i) {
      const int y_hi = std::max(1, h - 8);
      const int y0 = rng.uniformInt(0, y_hi - 1);
      const int bh_hi = std::max(5, static_cast<int>(static_cast<float>(h) * 0.08f));
      const int bh = rng.uniformInt(4, std::max(4, bh_hi - 1));
      const int shift =
          static_cast<int>(rng.uniform(-1.f, 1.f) * p.tear * static_cast<float>(w) * 0.06f);
      if (shift == 0) continue;
      const int y1 = std::min(h, y0 + bh);
      for (int y = y0; y < y1; ++y) {
        uint8_t* row = bgr + static_cast<size_t>(y) * static_cast<size_t>(stride);
        for (int c = 0; c < 3; ++c) rollRow(row, w, shift, c);
      }
    }
  }

  // 2) 色差：R 通道左移 k，B 通道右移 k（k 取整与 Python round 一致：五取偶）
  if (p.chroma > 0.f) {
    const int k = std::max(1, static_cast<int>(roundHalfEven(static_cast<double>(p.chroma))));
    for (int y = 0; y < h; ++y) {
      uint8_t* row = bgr + static_cast<size_t>(y) * static_cast<size_t>(stride);
      rollRow(row, w, -k, 2);
      rollRow(row, w, k, 0);
    }
  }

  // 3) 扫描线
  if (p.scanline > 0.f) {
    const float factor = 1.f - 0.55f * std::min(1.f, p.scanline);
    for (int y = 0; y < h; y += 2) {
      uint8_t* row = bgr + static_cast<size_t>(y) * static_cast<size_t>(stride);
      for (int x = 0; x < w * 3; ++x) row[x] = scaleTrunc(row[x], factor);
    }
    double phase = std::fmod(t * 0.35, 1.0);
    if (phase < 0.0) phase += 1.0;
    const int band_y = static_cast<int>(phase * static_cast<double>(h));
    const int y0 = std::max(0, band_y - 12);
    const int y1 = std::min(h, band_y + 12);
    const float boost = 1.f + 0.25f * p.scanline;
    for (int y = y0; y < y1; ++y) {
      uint8_t* row = bgr + static_cast<size_t>(y) * static_cast<size_t>(stride);
      for (int x = 0; x < w * 3; ++x) row[x] = scaleTrunc(row[x], boost);
    }
  }

  // 4) 噪点
  if (p.noise > 0.f) {
    ensureNoiseField(w, h);
    Rng rng(static_cast<uint64_t>(static_cast<int64_t>(t * 60.0)) + 3ULL);
    const int dy = rng.uniformInt(0, std::max(0, h - 1));
    const int dx = rng.uniformInt(0, std::max(0, w - 1));
    const float amp = p.noise * 26.0f;
    for (int y = 0; y < h; ++y) {
      int sy = (y - dy) % h;
      if (sy < 0) sy += h;
      uint8_t* row = bgr + static_cast<size_t>(y) * static_cast<size_t>(stride);
      for (int x = 0; x < w; ++x) {
        int sx = (x - dx) % w;
        if (sx < 0) sx += w;
        const float n = noise_field_[static_cast<size_t>(sy) * static_cast<size_t>(w) +
                                     static_cast<size_t>(sx)] * amp;
        uint8_t* px = row + static_cast<size_t>(x) * 3u;
        for (int c = 0; c < 3; ++c) {
          px[c] = static_cast<uint8_t>(clampf(static_cast<float>(px[c]) + n, 0.f, 255.f));
        }
      }
    }
  }

  // 5) 暗角
  if (p.vignette > 0.f) {
    const float strength = std::min(1.f, p.vignette);
    const float hw = static_cast<float>(w) * 0.5f;
    const float hh = static_cast<float>(h) * 0.5f;
    for (int y = 0; y < h; ++y) {
      const float ny = (static_cast<float>(y) - hh) / hh;
      uint8_t* row = bgr + static_cast<size_t>(y) * static_cast<size_t>(stride);
      for (int x = 0; x < w; ++x) {
        const float nx = (static_cast<float>(x) - hw) / hw;
        const float r2 = clampf(nx * nx + ny * ny, 0.f, 2.f) * 0.5f;
        const float m = 1.f - strength * r2;
        uint8_t* px = row + static_cast<size_t>(x) * 3u;
        for (int c = 0; c < 3; ++c) px[c] = scaleTrunc(px[c], m);
      }
    }
  }
}

void applyPostFx(uint8_t* bgr, int w, int h, int stride, const Params& p, double t) {
  static PostFx fx;  // 单线程使用
  fx.apply(bgr, w, h, stride, p, t);
}

}  // namespace camera_mask
