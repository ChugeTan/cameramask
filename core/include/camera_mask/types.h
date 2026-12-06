// 共享核心基础类型：向量、矩形、曲线。
// 不依赖任何平台 API。
#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

namespace camera_mask {

struct Vec3 {
  float x = 0.f;
  float y = 0.f;
  float z = 0.f;
};

// 像素矩形，左上角 (x0,y0)，右下角 (x1,y1)，半开区间。
struct RectI {
  int x0 = 0;
  int y0 = 0;
  int x1 = 0;
  int y1 = 0;

  bool empty() const { return x1 <= x0 || y1 <= y0; }
  int width() const { return x1 > x0 ? x1 - x0 : 0; }
  int height() const { return y1 > y0 ? y1 - y0 : 0; }
  long long area() const { return static_cast<long long>(width()) * height(); }

  void include(int ax0, int ay0, int ax1, int ay1) {
    if (ax1 <= ax0 || ay1 <= ay0) return;
    if (empty()) {
      x0 = ax0; y0 = ay0; x1 = ax1; y1 = ay1;
      return;
    }
    if (ax0 < x0) x0 = ax0;
    if (ay0 < y0) y0 = ay0;
    if (ax1 > x1) x1 = ax1;
    if (ay1 > y1) y1 = ay1;
  }

  void include(const RectI& r) { include(r.x0, r.y0, r.x1, r.y1); }
};

struct CurvePoint {
  float t = 0.f;
  float v = 0.f;
};

using Curve = std::vector<CurvePoint>;

// 与参考实现 windows_viewer/effect.py::curve_value 语义一致：
//   t <= 首点 -> 首点值；区间内线性插值；t 超过末点 -> 末点值；空曲线 -> 1.0。
float curveValue(const Curve& points, float t);

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// 与参考实现（Python round）一致：四舍六入五取偶。
// 屏幕矩形与色差像素偏移都用它，保证跨实现取整一致。
inline long roundHalfEven(double v) {
  const double f = std::floor(v);
  const double diff = v - f;
  if (diff > 0.5) return static_cast<long>(f) + 1;
  if (diff < 0.5) return static_cast<long>(f);
  const long i = static_cast<long>(f);
  return (i % 2 == 0) ? i : i + 1;
}

}  // namespace camera_mask
