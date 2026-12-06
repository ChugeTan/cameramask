#include "yuv_convert.h"

#include <algorithm>

namespace camera_mask_android {
namespace {

inline uint8_t clamp8(int v) { return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }

}  // namespace

void yuv420ToBgr(const uint8_t* y, int y_row_stride, const uint8_t* u, int u_row_stride,
                 int u_pix_stride, const uint8_t* v, int v_row_stride, int v_pix_stride, int width,
                 int height, int rotation, bool mirror, uint8_t* dst_bgr, int dst_stride,
                 int* out_w, int* out_h) {
  if (!y || !u || !v || !dst_bgr || width <= 0 || height <= 0) return;
  const int rot = ((rotation % 360) + 360) % 360;
  const bool swap = (rot == 90 || rot == 270);
  const int dw = swap ? height : width;
  const int dh = swap ? width : height;
  if (out_w) *out_w = dw;
  if (out_h) *out_h = dh;

  for (int dy = 0; dy < dh; ++dy) {
    uint8_t* row = dst_bgr + static_cast<size_t>(dy) * static_cast<size_t>(dst_stride);
    for (int dx = 0; dx < dw; ++dx) {
      int sx = dx;
      int sy = dy;
      if (rot == 90) {
        sx = dy;
        sy = height - 1 - dx;
      } else if (rot == 180) {
        sx = width - 1 - dx;
        sy = height - 1 - dy;
      } else if (rot == 270) {
        sx = width - 1 - dy;
        sy = dx;
      }
      const int yv = y[static_cast<size_t>(sy) * static_cast<size_t>(y_row_stride) + sx];
      const int cy = sy >> 1;
      const int cx = sx >> 1;
      const int uv = u[static_cast<size_t>(cy) * static_cast<size_t>(u_row_stride) +
                       static_cast<size_t>(cx) * static_cast<size_t>(u_pix_stride)];
      const int vv = v[static_cast<size_t>(cy) * static_cast<size_t>(v_row_stride) +
                       static_cast<size_t>(cx) * static_cast<size_t>(v_pix_stride)];
      const int c = yv - 16;
      const int d = uv - 128;
      const int e = vv - 128;
      const int r = (298 * c + 409 * e + 128) >> 8;
      const int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
      const int b = (298 * c + 516 * d + 128) >> 8;
      const int out_x = mirror ? (dw - 1 - dx) : dx;
      uint8_t* p = row + static_cast<size_t>(out_x) * 3u;
      p[0] = clamp8(b);
      p[1] = clamp8(g);
      p[2] = clamp8(r);
    }
  }
}

void bgrToRgba(const uint8_t* src, int width, int height, int src_stride, uint8_t* dst,
               int dst_stride) {
  if (!src || !dst) return;
  for (int y = 0; y < height; ++y) {
    const uint8_t* s = src + static_cast<size_t>(y) * static_cast<size_t>(src_stride);
    uint8_t* d = dst + static_cast<size_t>(y) * static_cast<size_t>(dst_stride);
    for (int x = 0; x < width; ++x) {
      d[x * 4 + 0] = s[x * 3 + 2];
      d[x * 4 + 1] = s[x * 3 + 1];
      d[x * 4 + 2] = s[x * 3 + 0];
      d[x * 4 + 3] = 255;
    }
  }
}

void rgbaToI420(const uint8_t* rgba, int width, int height, int stride, uint8_t* dst_i420) {
  if (!rgba || !dst_i420 || width <= 0 || height <= 0) return;
  const int cw = (width + 1) / 2;
  const int ch = (height + 1) / 2;
  uint8_t* y_plane = dst_i420;
  uint8_t* u_plane = y_plane + static_cast<size_t>(width) * static_cast<size_t>(height);
  uint8_t* v_plane = u_plane + static_cast<size_t>(cw) * static_cast<size_t>(ch);

  for (int y = 0; y < height; ++y) {
    const uint8_t* s = rgba + static_cast<size_t>(y) * static_cast<size_t>(stride);
    uint8_t* yd = y_plane + static_cast<size_t>(y) * static_cast<size_t>(width);
    for (int x = 0; x < width; ++x) {
      const int r = s[x * 4 + 0];
      const int g = s[x * 4 + 1];
      const int b = s[x * 4 + 2];
      const int yy = (66 * r + 129 * g + 25 * b + 128) >> 8;
      yd[x] = clamp8(yy + 16);
    }
  }
  for (int cy = 0; cy < ch; ++cy) {
    for (int cx = 0; cx < cw; ++cx) {
      // 取 2x2 邻域平均，避免单点采样带来的色度混叠。
      int r = 0;
      int g = 0;
      int b = 0;
      int n = 0;
      for (int oy = 0; oy < 2; ++oy) {
        const int sy = cy * 2 + oy;
        if (sy >= height) continue;
        const uint8_t* s = rgba + static_cast<size_t>(sy) * static_cast<size_t>(stride);
        for (int ox = 0; ox < 2; ++ox) {
          const int sx = cx * 2 + ox;
          if (sx >= width) continue;
          r += s[sx * 4 + 0];
          g += s[sx * 4 + 1];
          b += s[sx * 4 + 2];
          ++n;
        }
      }
      if (n == 0) continue;
      r /= n;
      g /= n;
      b /= n;
      const int uu = (-38 * r - 74 * g + 112 * b + 128) >> 8;
      const int vv = (112 * r - 94 * g - 18 * b + 128) >> 8;
      u_plane[static_cast<size_t>(cy) * static_cast<size_t>(cw) + cx] = clamp8(uu + 128);
      v_plane[static_cast<size_t>(cy) * static_cast<size_t>(cw) + cx] = clamp8(vv + 128);
    }
  }
}

}  // namespace camera_mask_android
