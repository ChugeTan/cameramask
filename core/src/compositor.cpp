#include "camera_mask/compositor.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "camera_mask/particles.h"

namespace camera_mask {
namespace {

inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// 对应 cv2.BORDER_REFLECT：边缘像素重复。
inline int reflectIndex(int v, int n) {
  if (n <= 1) return 0;
  while (v < 0 || v >= n) {
    if (v < 0) v = -v - 1;
    if (v >= n) v = 2 * n - 1 - v;
  }
  return v;
}

void nearestUpscale(const std::vector<float>& src, int sw, int sh, std::vector<float>& dst,
                    int dw, int dh) {
  dst.resize(static_cast<size_t>(dw) * static_cast<size_t>(dh));
  for (int y = 0; y < dh; ++y) {
    const int sy = std::min(sh - 1, static_cast<int>(static_cast<long long>(y) * sh / dh));
    for (int x = 0; x < dw; ++x) {
      const int sx = std::min(sw - 1, static_cast<int>(static_cast<long long>(x) * sw / dw));
      dst[static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)] =
          src[static_cast<size_t>(sy) * static_cast<size_t>(sw) + static_cast<size_t>(sx)];
    }
  }
}

void sampleBilinearReflect(const uint8_t* src, int w, int h, int stride, float mx, float my,
                           uint8_t* out) {
  const float flx = std::floor(mx);
  const float fly = std::floor(my);
  const int ix = static_cast<int>(flx);
  const int iy = static_cast<int>(fly);
  const float fx = mx - flx;
  const float fy = my - fly;
  const int x0 = reflectIndex(ix, w);
  const int x1 = reflectIndex(ix + 1, w);
  const int y0 = reflectIndex(iy, h);
  const int y1 = reflectIndex(iy + 1, h);
  const uint8_t* p00 = src + static_cast<size_t>(y0) * static_cast<size_t>(stride) + static_cast<size_t>(x0) * 3;
  const uint8_t* p10 = src + static_cast<size_t>(y0) * static_cast<size_t>(stride) + static_cast<size_t>(x1) * 3;
  const uint8_t* p01 = src + static_cast<size_t>(y1) * static_cast<size_t>(stride) + static_cast<size_t>(x0) * 3;
  const uint8_t* p11 = src + static_cast<size_t>(y1) * static_cast<size_t>(stride) + static_cast<size_t>(x1) * 3;
  for (int c = 0; c < 3; ++c) {
    const float top = static_cast<float>(p00[c]) * (1.f - fx) + static_cast<float>(p10[c]) * fx;
    const float bot = static_cast<float>(p01[c]) * (1.f - fx) + static_cast<float>(p11[c]) * fx;
    float v = top * (1.f - fy) + bot * fy;
    v = clampf(v, 0.f, 255.f);
    out[c] = static_cast<uint8_t>(v + 0.5f);
  }
}

}  // namespace

CpuCompositor::CpuCompositor(const NoiseTexture& noise) : noise_(noise) {}

void CpuCompositor::setNoise(const NoiseTexture& noise) {
  noise_ = noise;
  clearCaches();
}

void CpuCompositor::clearCaches() {
  cells_.clear();
  field_w_ = 0;
  field_h_ = 0;
  field_tile_ = -1.f;
  fx_.clear();
  fy_.clear();
}

const CpuCompositor::Cell& CpuCompositor::cell(int frame, int subuv) {
  const std::pair<int, int> key(frame, subuv);
  auto it = cells_.find(key);
  if (it != cells_.end()) return it->second;
  Cell c;
  noise_.cell(frame, subuv, c.data, c.w, c.h);
  return cells_.emplace(key, std::move(c)).first->second;
}

void CpuCompositor::ensureFields(int w, int h, float tile) {
  if (w == field_w_ && h == field_h_ && tile == field_tile_ && !fx_.empty()) return;
  noise_.fields(w, h, tile, fx_, fy_);
  field_w_ = w;
  field_h_ = h;
  field_tile_ = tile;
}

void CpuCompositor::render(const uint8_t* src, int w, int h, int src_stride, const RenderData& rd,
                           uint8_t* dst, int dst_stride, RenderStats* stats) {
  RenderStats local;
  if (stats) *stats = local;
  if (!src || !dst || w <= 0 || h <= 0) return;

  for (int y = 0; y < h; ++y) {
    std::memcpy(dst + static_cast<size_t>(y) * static_cast<size_t>(dst_stride),
                src + static_cast<size_t>(y) * static_cast<size_t>(src_stride),
                static_cast<size_t>(w) * 3u);
  }
  if (!rd.valid || rd.quads.empty()) {
    if (stats) *stats = local;
    return;
  }

  RectI region;
  int e0_count = 0;
  int e1_count = 0;

  // ---------- 1) 发射器 0：块状压暗 ----------
  const float block_b = rd.tint_b * rd.tint_strength;
  const float block_g = rd.tint_g * rd.tint_strength;
  const float block_r = rd.tint_r * rd.tint_strength;
  for (const BillboardQuad& q : rd.quads) {
    if (q.emitter != 0) continue;
    const int qx0 = clampi(static_cast<int>(std::lround(q.x0)), 0, w);
    const int qy0 = clampi(static_cast<int>(std::lround(q.y0)), 0, h);
    const int qx1 = clampi(static_cast<int>(std::lround(q.x1)), 0, w);
    const int qy1 = clampi(static_cast<int>(std::lround(q.y1)), 0, h);
    if (qx1 <= qx0 || qy1 <= qy0) continue;
    region.include(qx0, qy0, qx1, qy1);
    ++e0_count;

    const Cell& c = cell(q.frame, rd.e0_subuv);
    if (c.w <= 0 || c.h <= 0) continue;
    const int qw = qx1 - qx0;
    const int qh = qy1 - qy0;
    alpha_.resize(static_cast<size_t>(qw) * static_cast<size_t>(qh));
    const float thr = rd.e0_threshold;
    const float inv = 1.0f / std::max(1e-6f, 1.0f - thr);
    for (int y = 0; y < qh; ++y) {
      const int sy = std::min(c.h - 1, static_cast<int>(static_cast<long long>(y) * c.h / qh));
      for (int x = 0; x < qw; ++x) {
        const int sx = std::min(c.w - 1, static_cast<int>(static_cast<long long>(x) * c.w / qw));
        float a = (c.data[static_cast<size_t>(sy) * static_cast<size_t>(c.w) + static_cast<size_t>(sx)] - thr) * inv;
        a = clampf(a, 0.f, 1.f);
        if (rd.e0_alpha_exponent != 1.0f) a = std::pow(a, rd.e0_alpha_exponent);
        alpha_[static_cast<size_t>(y) * static_cast<size_t>(qw) + static_cast<size_t>(x)] =
            clampf(a * rd.e0_max_alpha, 0.f, 1.f);
      }
    }
    for (int y = 0; y < qh; ++y) {
      uint8_t* row = dst + static_cast<size_t>(qy0 + y) * static_cast<size_t>(dst_stride) +
                     static_cast<size_t>(qx0) * 3u;
      for (int x = 0; x < qw; ++x) {
        const float k = alpha_[static_cast<size_t>(y) * static_cast<size_t>(qw) + static_cast<size_t>(x)];
        uint8_t* p = row + static_cast<size_t>(x) * 3u;
        p[0] = static_cast<uint8_t>(clampf(static_cast<float>(p[0]) * (1.f - k) + block_b * k, 0.f, 255.f));
        p[1] = static_cast<uint8_t>(clampf(static_cast<float>(p[1]) * (1.f - k) + block_g * k, 0.f, 255.f));
        p[2] = static_cast<uint8_t>(clampf(static_cast<float>(p[2]) * (1.f - k) + block_r * k, 0.f, 255.f));
      }
    }
  }

  // ---------- 2) 发射器 1：屏幕空间位移 ----------
  RectI bb;
  for (const BillboardQuad& q : rd.quads) {
    if (q.emitter != 1 || q.alpha <= 0.f) continue;
    const int qx0 = clampi(static_cast<int>(std::lround(q.x0)), 0, w);
    const int qy0 = clampi(static_cast<int>(std::lround(q.y0)), 0, h);
    const int qx1 = clampi(static_cast<int>(std::lround(q.x1)), 0, w);
    const int qy1 = clampi(static_cast<int>(std::lround(q.y1)), 0, h);
    if (qx1 <= qx0 || qy1 <= qy0) continue;
    bb.include(qx0, qy0, qx1, qy1);
  }

  double cover_area = 0.0;
  double mean_disp = 0.0;
  double max_disp = 0.0;

  if (!bb.empty()) {
    const int bw = bb.width();
    const int bh = bb.height();
    ensureFields(w, h, rd.distortion_tile_px);
    disp_x_.assign(static_cast<size_t>(bw) * static_cast<size_t>(bh), 0.f);
    disp_y_.assign(static_cast<size_t>(bw) * static_cast<size_t>(bh), 0.f);
    cover_.assign(static_cast<size_t>(bw) * static_cast<size_t>(bh), 0.f);

    for (const BillboardQuad& q : rd.quads) {
      if (q.emitter != 1 || q.alpha <= 0.f) continue;
      const int qx0 = clampi(static_cast<int>(std::lround(q.x0)), 0, w);
      const int qy0 = clampi(static_cast<int>(std::lround(q.y0)), 0, h);
      const int qx1 = clampi(static_cast<int>(std::lround(q.x1)), 0, w);
      const int qy1 = clampi(static_cast<int>(std::lround(q.y1)), 0, h);
      if (qx1 <= qx0 || qy1 <= qy0) continue;
      region.include(qx0, qy0, qx1, qy1);
      ++e1_count;
      const float kx = rd.distortion_strength_x * q.alpha;
      const float ky = rd.distortion_strength_y * q.alpha;
      for (int y = qy0; y < qy1; ++y) {
        for (int x = qx0; x < qx1; ++x) {
          const size_t fi = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
          const size_t bi = static_cast<size_t>(y - bb.y0) * static_cast<size_t>(bw) +
                            static_cast<size_t>(x - bb.x0);
          disp_x_[bi] = ((fx_[fi] - 0.5f) * 2.0f + q.seed) * kx;
          disp_y_[bi] = ((fy_[fi] - 0.5f) * 2.0f + q.seed * 0.5f) * ky;
          cover_[bi] = std::max(cover_[bi], q.alpha);
        }
      }
    }

    if (rd.block_px > 1) {
      const int k = rd.block_px;
      const int sw = std::max(1, bw / k);
      const int sh = std::max(1, bh / k);
      areaResize(disp_x_, bw, bh, sw, sh, tmp_a_);
      nearestUpscale(tmp_a_, sw, sh, disp_x_, bw, bh);
      areaResize(disp_y_, bw, bh, sw, sh, tmp_a_);
      nearestUpscale(tmp_a_, sw, sh, disp_y_, bw, bh);
    }

    if (rd.lines_distortion > 0.f && rd.lines_size > 0.f) {
      const int band = std::max(1, static_cast<int>(rd.lines_size));
      Rng rng(7);
      for (int y = bb.y0; y < bb.y1; y += band) {
        const float shift =
            rng.uniform(-1.f, 1.f) * rd.lines_distortion * rd.distortion_strength_x * 0.5f;
        const int yend = std::min(bb.y1, y + band);
        for (int yy = y; yy < yend; ++yy) {
          for (int x = 0; x < bw; ++x) {
            const size_t bi = static_cast<size_t>(yy - bb.y0) * static_cast<size_t>(bw) +
                              static_cast<size_t>(x);
            disp_x_[bi] += shift * cover_[bi];
          }
        }
      }
    }

    // 统计（覆盖区位移）
    for (size_t i = 0; i < cover_.size(); ++i) {
      if (cover_[i] <= 0.f) continue;
      const double d = std::hypot(static_cast<double>(disp_x_[i]), static_cast<double>(disp_y_[i]));
      cover_area += 1.0;
      mean_disp += d;
      if (d > max_disp) max_disp = d;
    }
    if (cover_area > 0.0) mean_disp /= cover_area;

    // remap（读取已含块状压暗的 dst，写入临时缓冲）
    sub_.resize(static_cast<size_t>(bw) * static_cast<size_t>(bh) * 3u);
    for (int y = 0; y < bh; ++y) {
      for (int x = 0; x < bw; ++x) {
        const size_t bi = static_cast<size_t>(y) * static_cast<size_t>(bw) + static_cast<size_t>(x);
        const float mx = static_cast<float>(bb.x0 + x) + disp_x_[bi];
        const float my = static_cast<float>(bb.y0 + y) + disp_y_[bi];
        sampleBilinearReflect(dst, w, h, dst_stride, mx, my, &sub_[bi * 3u]);
      }
    }

    if (rd.tint_strength > 0.f) {
      for (int y = 0; y < bh; ++y) {
        for (int x = 0; x < bw; ++x) {
          const size_t bi = static_cast<size_t>(y) * static_cast<size_t>(bw) + static_cast<size_t>(x);
          const size_t fi = static_cast<size_t>(bb.y0 + y) * static_cast<size_t>(w) +
                            static_cast<size_t>(bb.x0 + x);
          const float mask = clampf((fx_[fi] - 0.35f) / 0.35f, 0.f, 1.f);
          const float tint = clampf(cover_[bi] * mask * rd.tint_strength * 0.85f, 0.f, 1.f);
          if (tint <= 0.f) continue;
          uint8_t* p = &sub_[bi * 3u];
          p[0] = static_cast<uint8_t>(clampf(static_cast<float>(p[0]) * (1.f - tint) + rd.tint_b * tint, 0.f, 255.f));
          p[1] = static_cast<uint8_t>(clampf(static_cast<float>(p[1]) * (1.f - tint) + rd.tint_g * tint, 0.f, 255.f));
          p[2] = static_cast<uint8_t>(clampf(static_cast<float>(p[2]) * (1.f - tint) + rd.tint_r * tint, 0.f, 255.f));
        }
      }
    }

    for (int y = 0; y < bh; ++y) {
      std::memcpy(dst + static_cast<size_t>(bb.y0 + y) * static_cast<size_t>(dst_stride) +
                      static_cast<size_t>(bb.x0) * 3u,
                  &sub_[static_cast<size_t>(y) * static_cast<size_t>(bw) * 3u],
                  static_cast<size_t>(bw) * 3u);
    }
  }

  local.region = region;
  local.e0_quads = e0_count;
  local.e1_quads = e1_count;
  local.cover_area = cover_area;
  local.mean_disp = mean_disp;
  local.max_disp = max_disp;
  if (stats) *stats = local;
}

}  // namespace camera_mask
