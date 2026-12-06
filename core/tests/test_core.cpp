// 共享核心单元测试（无第三方测试框架）。
// 运行：camera_mask_tests [--spec <spec/default_params.json>] [--presets <spec/presets.json>]

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include "camera_mask/compositor.h"
#include "camera_mask/effect.h"
#include "camera_mask/face_state.h"
#include "camera_mask/file_io.h"
#include "camera_mask/json.h"
#include "camera_mask/mount.h"
#include "camera_mask/noise.h"
#include "camera_mask/one_euro.h"
#include "camera_mask/params.h"
#include "camera_mask/particles.h"
#include "camera_mask/postfx.h"
#include "camera_mask/privacy.h"
#include "camera_mask/quality.h"
#include "camera_mask/render_data.h"
#include "camera_mask/tracker.h"
#include "camera_mask/types.h"

using namespace camera_mask;

namespace {

int g_checks = 0;
int g_failures = 0;
const char* g_current = "";

void reportFailure(const char* file, int line, const char* expr) {
  ++g_failures;
  std::printf("  FAIL [%s] %s:%d  %s\n", g_current, file, line, expr);
}

#define CHECK(cond)                                              \
  do {                                                           \
    ++g_checks;                                                  \
    if (!(cond)) reportFailure(__FILE__, __LINE__, #cond);       \
  } while (0)

#define CHECK_NEAR(a, b, tol)                                                          \
  do {                                                                                 \
    ++g_checks;                                                                        \
    const double _a = static_cast<double>(a);                                          \
    const double _b = static_cast<double>(b);                                          \
    if (std::fabs(_a - _b) > static_cast<double>(tol)) {                               \
      reportFailure(__FILE__, __LINE__, #a " ~= " #b);                                 \
      std::printf("    got %.9g, expected %.9g (tol %.3g)\n", _a, _b,                  \
                  static_cast<double>(tol));                                           \
    }                                                                                  \
  } while (0)

NoiseTexture makeNoise(int w = 512, int h = 512) {
  std::vector<float> d(static_cast<size_t>(w) * static_cast<size_t>(h));
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const unsigned v =
          static_cast<unsigned>((x * 131u + y * 71u + static_cast<unsigned>((x * y) % 97)) % 256u);
      d[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] =
          static_cast<float>(v) / 255.f;
    }
  }
  return NoiseTexture(w, h, std::move(d));
}

FaceDetection makeDet(float cx, float cy, float w, float h, float yaw = 0.f, float pitch = 0.f,
                      float roll = 0.f, float score = 1.f) {
  FaceDetection d;
  d.found = true;
  d.cx = cx;
  d.cy = cy;
  d.width_px = w;
  d.height_px = h;
  d.yaw = yaw;
  d.pitch = pitch;
  d.roll = roll;
  d.score = score;
  return d;
}

FramePacket makeFrame(int w, int h, double t) {
  FramePacket f;
  f.width = w;
  f.height = h;
  f.timestamp_s = t;
  return f;
}

std::vector<uint8_t> makeGrayFrame(int w, int h, uint8_t value) {
  std::vector<uint8_t> buf(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u, value);
  return buf;
}

float lumaAt(const std::vector<uint8_t>& buf, int w, int x, int y) {
  const uint8_t* p = &buf[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3u];
  return 0.114f * static_cast<float>(p[0]) + 0.587f * static_cast<float>(p[1]) +
         0.299f * static_cast<float>(p[2]);
}

// ---------------------------------------------------------------- 曲线

void testCurve() {
  Curve c = {{0.f, 0.f}, {0.5f, 1.f}, {1.f, 0.f}};
  CHECK_NEAR(curveValue(c, -1.f), 0.f, 1e-6);
  CHECK_NEAR(curveValue(c, 0.f), 0.f, 1e-6);
  CHECK_NEAR(curveValue(c, 0.25f), 0.5f, 1e-6);
  CHECK_NEAR(curveValue(c, 0.5f), 1.f, 1e-6);
  CHECK_NEAR(curveValue(c, 0.75f), 0.5f, 1e-6);
  CHECK_NEAR(curveValue(c, 2.f), 0.f, 1e-6);
  Curve empty;
  CHECK_NEAR(curveValue(empty, 0.3f), 1.f, 1e-6);
  Curve flat = {{0.f, 2.f}, {0.f, 5.f}};
  CHECK_NEAR(curveValue(flat, 0.f), 2.f, 1e-6);  // t <= 首点
}

// ---------------------------------------------------------------- One Euro

void testOneEuro() {
  OneEuroFilter f(1.5f, 0.02f, 1.0f);
  CHECK(!f.initialized());
  CHECK_NEAR(f(100.0, 0.0), 100.0, 1e-9);  // 首样本直接透传
  CHECK(f.initialized());

  // 阶跃输入：输出应单调趋近目标，且不会越过目标。
  double prev = 100.0;
  bool monotonic = true;
  bool overshoot = false;
  for (int i = 1; i <= 120; ++i) {
    const double v = f(200.0, i * (1.0 / 60.0));
    if (v < prev - 1e-9) monotonic = false;
    if (v > 200.0 + 1e-9) overshoot = true;
    prev = v;
  }
  CHECK(monotonic);
  CHECK(!overshoot);
  CHECK(prev > 190.0);

  // 抖动抑制：滤波后的方差应明显小于输入方差。
  OneEuroFilter g(1.5f, 0.02f, 1.0f);
  double in_sq = 0.0;
  double out_sq = 0.0;
  for (int i = 0; i < 600; ++i) {
    const double noise = (i % 2 == 0 ? 1.0 : -1.0);
    const double x = 100.0 + noise;
    const double y = g(x, i * (1.0 / 60.0));
    in_sq += (x - 100.0) * (x - 100.0);
    out_sq += (y - 100.0) * (y - 100.0);
  }
  CHECK(out_sq < in_sq * 0.5);

  f.reset();
  CHECK(!f.initialized());
}

// ---------------------------------------------------------------- Rng

void testRng() {
  Rng a(1234, 1);
  Rng b(1234, 1);
  Rng c(1234, 2);
  bool same = true;
  bool differs = false;
  for (int i = 0; i < 64; ++i) {
    const uint32_t va = a.nextU32();
    const uint32_t vb = b.nextU32();
    const uint32_t vc = c.nextU32();
    if (va != vb) same = false;
    if (va != vc) differs = true;
  }
  CHECK(same);     // 同种子同流：可复现
  CHECK(differs);  // 不同流：序列不同

  Rng r(42, 1);
  double sum = 0.0;
  bool in_range = true;
  const int n = 20000;
  for (int i = 0; i < n; ++i) {
    const float u = r.uniform();
    if (u < 0.f || u >= 1.f) in_range = false;
    sum += u;
  }
  CHECK(in_range);
  CHECK_NEAR(sum / n, 0.5, 0.02);

  Rng ri(7, 1);
  bool int_ok = true;
  for (int i = 0; i < 1000; ++i) {
    const int v = ri.uniformInt(0, 15);
    if (v < 0 || v > 15) int_ok = false;
  }
  CHECK(int_ok);
  CHECK(ri.uniformInt(3, 3) == 3);
}

// ---------------------------------------------------------------- 发射器

void testEmitterE0() {
  Params p = defaultParams();
  Emitter e(0, 20261205);
  const double dt = 1.0 / 60.0;
  double t = 0.0;
  for (int i = 0; i < 600; ++i) {
    t += dt;
    e.update(t, dt, p);
  }
  CHECK(!e.particles().empty());
  CHECK(static_cast<int>(e.particles().size()) <= p.e0_max_particles);
  bool ok = true;
  for (const Particle& q : e.particles()) {
    if (q.life < p.e0_life_min || q.life > p.e0_life_max) ok = false;
    if (q.frame < 0 || q.frame > p.e0_frame_max) ok = false;
    if (q.sx != q.sy) ok = false;
    if (q.sx < p.e0_size_min * p.e0_size_scale - 1e-6f ||
        q.sx > p.e0_size_max * p.e0_size_scale + 1e-6f) {
      ok = false;
    }
    if (std::fabs(q.x) > 0.5f * p.e0_box_x + 1e-6f) ok = false;
    if (std::fabs(q.y) > 0.5f * p.e0_box_y + 1e-6f) ok = false;
    if (std::fabs(q.z) > 0.5f * p.e0_box_z + 1e-6f) ok = false;
    if (q.seed < -1.f || q.seed > 1.f) ok = false;
    if ((t - q.birth) >= static_cast<double>(q.life)) ok = false;  // 过期粒子必须被剔除
  }
  CHECK(ok);

  // 数量上限生效。
  Params capped = p;
  capped.e0_max_particles = 5;
  Emitter e2(0, 1);
  double t2 = 0.0;
  for (int i = 0; i < 300; ++i) {
    t2 += dt;
    e2.update(t2, dt, capped);
  }
  CHECK(static_cast<int>(e2.particles().size()) <= 5);

  // 关闭后清空。
  Params off = p;
  off.e0_enabled = false;
  e2.update(t2 + dt, dt, off);
  CHECK(e2.particles().empty());

  // 出生率曲线：一个发射周期（1 s）内的出生数应接近曲线积分（约 58）。
  // 把寿命拉长并取消上限，避免死亡与封顶干扰计数。
  Params no_cap = p;
  no_cap.e0_max_particles = 100000;
  no_cap.e0_life_min = 5.f;
  no_cap.e0_life_max = 5.f;
  Emitter e3(0, 99);
  double t3 = 0.0;
  for (int i = 0; i < 60; ++i) {
    t3 += dt;
    e3.update(t3, dt, no_cap);
  }
  const double spawned = static_cast<double>(e3.particles().size());
  CHECK(spawned > 45.0);
  CHECK(spawned < 70.0);

  e3.clear();
  CHECK(e3.particles().empty());
}

void testEmitterE1() {
  Params p = defaultParams();
  Emitter e(1, 20261206);
  const double dt = 1.0 / 60.0;
  double t = 0.0;
  for (int i = 0; i < 900; ++i) {  // 15 秒，进入稳态
    t += dt;
    e.update(t, dt, p);
  }
  const size_t n = e.particles().size();
  // 稳态：出生率 150/s × 平均寿命 1.25 s ≈ 187.5，上限 210。
  CHECK(n <= static_cast<size_t>(p.e1_max_particles));
  CHECK(n >= 165);
  CHECK(n <= 205);

  bool ok = true;
  for (const Particle& q : e.particles()) {
    if (q.life < p.e1_life_min || q.life > p.e1_life_max) ok = false;
    if (q.sx < p.e1_size_min_x * p.e1_size_scale - 1e-6f ||
        q.sx > p.e1_size_max_x * p.e1_size_scale + 1e-6f) {
      ok = false;
    }
    if (q.sy < p.e1_size_min_y * p.e1_size_scale - 1e-6f ||
        q.sy > p.e1_size_max_y * p.e1_size_scale + 1e-6f) {
      ok = false;
    }
    if (q.frame != 0) ok = false;
    if ((t - q.birth) >= static_cast<double>(q.life)) ok = false;
  }
  CHECK(ok);

  // 粒子缩放（仅降级时使用）应同时降低上限与出生率。
  Emitter scaled(1, 5);
  double ts = 0.0;
  for (int i = 0; i < 900; ++i) {
    ts += dt;
    scaled.update(ts, dt, p, 0.5f, 1.f);
  }
  CHECK(static_cast<int>(scaled.particles().size()) <= 105);
  CHECK(scaled.particles().size() < n);

  // 出生盒放大（保守覆盖）应扩大粒子分布范围。
  Emitter big(1, 6);
  double tb = 0.0;
  float max_abs_x = 0.f;
  for (int i = 0; i < 900; ++i) {
    tb += dt;
    big.update(tb, dt, p, 1.f, 1.5f);
    for (const Particle& q : big.particles()) max_abs_x = std::max(max_abs_x, std::fabs(q.x));
  }
  CHECK(max_abs_x > 0.5f * p.e1_box_x);  // 超过原始盒半宽
  CHECK(max_abs_x <= 0.5f * p.e1_box_x * 1.5f + 1e-6f);
}

// ---------------------------------------------------------------- 挂载与投影

void testMount() {
  float r[9];
  headRotation(0.f, 0.f, 0.f, r);
  for (int i = 0; i < 9; ++i) CHECK_NEAR(r[i], (i % 4 == 0) ? 1.f : 0.f, 1e-6);

  // 正交性：R * R^T = I，det = 1。
  const float angles[3] = {0.4f, -0.7f, 1.1f};
  headRotation(angles[0], angles[1], angles[2], r);
  bool orthonormal = true;
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      double s = 0.0;
      for (int k = 0; k < 3; ++k) s += static_cast<double>(r[i * 3 + k]) * r[j * 3 + k];
      if (std::fabs(s - (i == j ? 1.0 : 0.0)) > 1e-5) orthonormal = false;
    }
  }
  CHECK(orthonormal);
  const double det = static_cast<double>(r[0]) * (r[4] * r[8] - r[5] * r[7]) -
                     static_cast<double>(r[1]) * (r[3] * r[8] - r[5] * r[6]) +
                     static_cast<double>(r[2]) * (r[3] * r[7] - r[4] * r[6]);
  CHECK_NEAR(det, 1.0, 1e-5);

  // yaw = 90°：局部 +X 转到 -Z。
  const double kHalfPi = 3.14159265358979323846 / 2.0;
  headRotation(static_cast<float>(kHalfPi), 0.f, 0.f, r);
  CHECK_NEAR(r[0], 0.f, 1e-5);
  CHECK_NEAR(r[2], 1.f, 1e-5);
  CHECK_NEAR(r[6], -1.f, 1e-5);

  // 投影：头部偏移向上 -> 屏幕 Y 减小；z 越大越远（persp < 1）。
  Params p = defaultParams();
  Particle q;
  q.x = 0.f;
  q.y = 0.f;
  q.z = 0.f;
  headRotation(0.f, 0.f, 0.f, r);
  const Projected pr = projectParticle(q, r, p, 320.f, 180.f, 800.f);
  CHECK_NEAR(pr.sx, 320.f, 1e-3);
  CHECK_NEAR(pr.sy, 180.f - p.head_offset_y * 800.f, 1e-2);
  CHECK_NEAR(pr.persp, 1.f, 1e-6);

  Particle far_q = q;
  far_q.z = 0.1f;
  const Projected far_pr = projectParticle(far_q, r, p, 320.f, 180.f, 800.f);
  CHECK(far_pr.persp < 1.f);
  CHECK_NEAR(far_pr.persp, 1.f / (1.f + 0.1f * 0.6f), 1e-5);

  Particle near_q = q;
  near_q.z = -2.f;  // 触发 0.35 下限
  const Projected near_pr = projectParticle(near_q, r, p, 320.f, 180.f, 800.f);
  CHECK_NEAR(near_pr.persp, 1.f / 0.35f, 1e-5);
}

// ---------------------------------------------------------------- 噪声纹理

void testNoise() {
  const NoiseTexture n = makeNoise(512, 512);
  CHECK(n.valid());
  CHECK(n.width() == 512 && n.height() == 512);
  CHECK_NEAR(n.at(3, 4), n.data()[static_cast<size_t>(4) * 512 + 3], 1e-6);
  CHECK_NEAR(n.at(-1, 0), 0.f, 1e-6);
  CHECK_NEAR(n.at(512, 0), 0.f, 1e-6);

  std::vector<float> cell;
  int cw = 0;
  int ch = 0;
  n.cell(0, 13, cell, cw, ch);
  CHECK(cw == 39 && ch == 39);
  CHECK(cell.size() == static_cast<size_t>(39 * 39));
  CHECK_NEAR(cell[0], n.at(0, 0), 1e-6);

  // 帧号超出图集：与参考实现一致，回退或截断，不越界。
  n.cell(169, 13, cell, cw, ch);
  CHECK(cw > 0 && ch > 0);
  CHECK(cw <= 39 && ch <= 39);

  n.cell(0, 1, cell, cw, ch);
  CHECK(cw == 512 && ch == 512);

  // 面积缩放：4×4 -> 1×1 等于均值。
  std::vector<float> src(16);
  for (int i = 0; i < 16; ++i) src[static_cast<size_t>(i)] = static_cast<float>(i);
  std::vector<float> dst;
  areaResize(src, 4, 4, 1, 1, dst);
  CHECK(dst.size() == 1);
  CHECK_NEAR(dst[0], 7.5, 1e-5);

  // 平铺噪声场：尺寸正确，取值落在源纹理范围内，均值接近源均值。
  std::vector<float> fx;
  std::vector<float> fy;
  n.fields(64, 32, 4.f, fx, fy);
  CHECK(fx.size() == static_cast<size_t>(64 * 32));
  CHECK(fy.size() == static_cast<size_t>(64 * 32));
  double sum_src = 0.0;
  for (float v : n.data()) sum_src += v;
  const double mean_src = sum_src / static_cast<double>(n.data().size());
  double sum_fx = 0.0;
  float min_v = 1.f;
  float max_v = 0.f;
  for (float v : fx) {
    sum_fx += v;
    min_v = std::min(min_v, v);
    max_v = std::max(max_v, v);
  }
  const double mean_fx = sum_fx / static_cast<double>(fx.size());
  CHECK(min_v >= 0.f && max_v <= 1.f);
  CHECK_NEAR(mean_fx, mean_src, 0.05);

  NoiseTexture invalid;
  CHECK(!invalid.valid());
  std::vector<float> tmp;
  invalid.cell(0, 13, tmp, cw, ch);
  CHECK(cw == 0 && ch == 0);
}

// ---------------------------------------------------------------- 参数

void testParamsDefaults() {
  const Params p = defaultParams();
  CHECK(p.tint_color == "#C9973A");
  CHECK_NEAR(p.tint_strength, 0.f, 1e-9);
  CHECK(p.e0_enabled && p.e1_enabled);
  CHECK(p.e0_max_particles == 20);
  CHECK(p.e0_subuv == 13);
  CHECK(p.e0_frame_max == 15);
  CHECK_NEAR(p.e0_max_alpha, 1.5f, 1e-6);
  CHECK_NEAR(p.e0_no_alpha_on_texture, 0.609272f, 1e-6);
  CHECK_NEAR(p.e0_alpha_exponent, 5.0f, 1e-6);
  CHECK_NEAR(p.e0_life_min, 0.15f, 1e-6);
  CHECK_NEAR(p.e0_life_max, 0.30f, 1e-6);
  CHECK_NEAR(p.e0_size_min, 0.01f, 1e-6);
  CHECK_NEAR(p.e0_size_max, 0.12f, 1e-6);
  CHECK_NEAR(p.e0_size_scale, 0.30f, 1e-6);
  CHECK_NEAR(p.e0_box_x, 0.18f, 1e-6);
  CHECK_NEAR(p.e0_box_y, 0.20f, 1e-6);
  CHECK_NEAR(p.e0_box_z, 0.18f, 1e-6);
  CHECK(p.e0_birth_curve.size() == 8);
  CHECK_NEAR(p.e0_birth_curve.front().v, 78.8702393f, 1e-4);
  CHECK_NEAR(p.e0_birth_curve.back().v, 54.8233757f, 1e-4);

  CHECK(p.e1_max_particles == 210);
  CHECK_NEAR(p.e1_birth_rate, 150.f, 1e-6);
  CHECK_NEAR(p.e1_life_min, 1.0f, 1e-6);
  CHECK_NEAR(p.e1_life_max, 1.5f, 1e-6);
  CHECK_NEAR(p.e1_size_min_x, 0.01f, 1e-6);
  CHECK_NEAR(p.e1_size_max_x, 0.10f, 1e-6);
  CHECK_NEAR(p.e1_size_min_y, 0.01f, 1e-6);
  CHECK_NEAR(p.e1_size_max_y, 0.30f, 1e-6);
  CHECK_NEAR(p.e1_size_scale, 0.50f, 1e-6);
  CHECK_NEAR(p.e1_box_x, 0.16f, 1e-6);
  CHECK_NEAR(p.e1_box_y, 0.18f, 1e-6);
  CHECK_NEAR(p.e1_box_z, 0.18f, 1e-6);
  CHECK(p.e1_alpha_curve.size() == 3);
  CHECK_NEAR(p.e1_alpha_curve[1].t, 0.039982f, 1e-6);
  CHECK_NEAR(p.e1_alpha_curve[1].v, 1.f, 1e-6);

  CHECK_NEAR(p.distortion_multiplier, 0.20f, 1e-6);
  CHECK_NEAR(p.distortion_size, 4.0f, 1e-6);
  CHECK_NEAR(p.sampled_distort_size_x, 0.10f, 1e-6);
  CHECK_NEAR(p.sampled_distort_size_y, 0.10f, 1e-6);
  CHECK_NEAR(p.lines_size, 500.f, 1e-6);
  CHECK_NEAR(p.lines_distortion, 0.f, 1e-9);
  CHECK_NEAR(p.use_reveal_mask, 1.f, 1e-6);
  CHECK(p.block_px == 0);
  CHECK_NEAR(p.head_offset_x, 0.f, 1e-9);
  CHECK_NEAR(p.head_offset_y, 0.02f, 1e-6);
  CHECK_NEAR(p.head_offset_z, 0.f, 1e-9);
  CHECK_NEAR(p.face_width_m, 0.15f, 1e-6);
  CHECK_NEAR(p.scanline, 0.f, 1e-9);
  CHECK_NEAR(p.chroma, 0.f, 1e-9);
  CHECK_NEAR(p.noise, 0.f, 1e-9);
  CHECK_NEAR(p.vignette, 0.f, 1e-9);
  CHECK_NEAR(p.tear, 0.f, 1e-9);
  CHECK(!p.hud);

  std::string err;
  CHECK(validateParams(p, &err));
}

void testParamsJson() {
  const Params p = defaultParams();
  const std::string text = serializeParamsJson(p, true);
  Params q;
  std::string err;
  CHECK(parseParamsJson(text, q, &err));
  CHECK(q == p);  // 往返一致

  // 带 params 包装的格式（spec/default_params.json）。
  const std::string wrapped = "{\"specVersion\":\"v1\",\"params\":" + text + "}";
  Params w;
  CHECK(parseParamsJson(wrapped, w, &err));
  CHECK(w == p);

  // 未知键被忽略；缺失键保持默认值。
  Params partial;
  CHECK(parseParamsJson("{\"tint_strength\":0.5,\"unknown\":123}", partial, &err));
  CHECK_NEAR(partial.tint_strength, 0.5f, 1e-6);
  CHECK(partial.e1_max_particles == 210);

  // 曲线解析。
  Params curve_p;
  CHECK(parseParamsJson("{\"e0_birth_curve\":[[0,1],[0.5,2],[1,3]]}", curve_p, &err));
  CHECK(curve_p.e0_birth_curve.size() == 3);
  CHECK_NEAR(curveValue(curve_p.e0_birth_curve, 0.25f), 1.5f, 1e-5);

  // 非法 JSON。
  Params bad;
  CHECK(!parseParamsJson("{\"tint_strength\":", bad, &err));
  CHECK(!err.empty());

  // 校验：非法取值被拒绝。
  Params invalid = p;
  invalid.e0_life_min = 0.5f;
  invalid.e0_life_max = 0.2f;
  CHECK(!validateParams(invalid, &err));
  invalid = p;
  invalid.face_width_m = 0.f;
  CHECK(!validateParams(invalid, &err));
  invalid = p;
  invalid.tint_strength = 1.5f;
  CHECK(!validateParams(invalid, &err));

  // 颜色解析。
  float r = 0.f;
  float g = 0.f;
  float b = 0.f;
  parseHexColor("#FF6F31", r, g, b);
  CHECK_NEAR(r, 255.f, 1e-3);
  CHECK_NEAR(g, 111.f, 1e-3);
  CHECK_NEAR(b, 49.f, 1e-3);
  parseHexColor("zz", r, g, b);  // 非法输入回退到 #C9973A
  CHECK_NEAR(r, 201.f, 1e-3);
  CHECK_NEAR(g, 151.f, 1e-3);
  CHECK_NEAR(b, 58.f, 1e-3);
}

void testParamsSpecFile(const std::string& spec_path, const std::string& presets_path) {
  if (!spec_path.empty()) {
    std::string text;
    std::string err;
    if (readTextFile(spec_path, text, &err)) {
      Params from_file;
      CHECK(parseParamsJson(text, from_file, &err));
      const Params def = defaultParams();
      CHECK(from_file == def);  // 冻结参数文件与核心默认值一致
    } else {
      std::printf("  SKIP spec 文件不可读: %s\n", spec_path.c_str());
    }
  }
  if (!presets_path.empty()) {
    std::string text;
    std::string err;
    if (readTextFile(presets_path, text, &err)) {
      std::vector<std::pair<std::string, Params>> presets;
      CHECK(parsePresetsJson(text, presets, &err));
      CHECK(presets.size() >= 5);
      bool found_default = false;
      for (const auto& kv : presets) {
        if (kv.first == "透明（默认）") {
          found_default = true;
          CHECK(kv.second == defaultParams());
        }
        CHECK(validateParams(kv.second, &err));
      }
      CHECK(found_default);
    } else {
      std::printf("  SKIP presets 文件不可读: %s\n", presets_path.c_str());
    }
  }
}

// ---------------------------------------------------------------- 面部状态

void testFaceState() {
  // 单位矩阵 -> 欧拉角为 0。
  const float ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  float yaw = 1.f;
  float pitch = 1.f;
  float roll = 1.f;
  eulerFromMatrix(ident, yaw, pitch, roll);
  CHECK_NEAR(yaw, 0.f, 1e-6);
  CHECK_NEAR(pitch, 0.f, 1e-6);
  CHECK_NEAR(roll, 0.f, 1e-6);

  // 由 Ry(yaw) 构造矩阵，验证反解一致。
  const double a = 0.35;
  const float ry[16] = {static_cast<float>(std::cos(a)), 0, static_cast<float>(std::sin(a)), 0,
                        0,                                  1, 0,                                 0,
                        static_cast<float>(-std::sin(a)), 0, static_cast<float>(std::cos(a)), 0,
                        0,                                  0, 0,                                 1};
  eulerFromMatrix(ry, yaw, pitch, roll);
  CHECK_NEAR(yaw, a, 1e-5);
  CHECK_NEAR(pitch, 0.f, 1e-5);
  CHECK_NEAR(roll, 0.f, 1e-5);

  // 关键点 -> 检测。
  std::vector<Vec3> lm(478);
  for (size_t i = 0; i < lm.size(); ++i) lm[i] = Vec3{0.5f, 0.5f, 0.f};
  lm[234] = Vec3{0.40f, 0.50f, 0.f};
  lm[454] = Vec3{0.60f, 0.50f, 0.f};
  lm[10] = Vec3{0.50f, 0.30f, 0.f};
  lm[152] = Vec3{0.50f, 0.70f, 0.f};
  const FaceDetection det = detectionFromLandmarks(lm, 640, 360);
  CHECK(det.found);
  CHECK_NEAR(det.width_px, 128.f, 1e-3);
  CHECK_NEAR(det.height_px, 144.f, 1e-3);
  CHECK_NEAR(det.cx, 320.f, 1e-3);
  CHECK_NEAR(det.cy, 180.f, 1e-3);

  // 关键点不足 -> 不产生检测。
  std::vector<Vec3> few(10);
  CHECK(!detectionFromLandmarks(few, 640, 360).found);

  // 滤波：首帧透传，px_per_m = 脸宽 / face_width_m。
  FaceStateFilter filter;
  FaceState s0 = filter.update(det, 0.0, 0.15f, 3);
  CHECK(s0.found);
  CHECK(s0.track_id == 3);
  CHECK_NEAR(s0.cx, det.cx, 1e-4);
  CHECK_NEAR(s0.px_per_m, det.width_px / 0.15f, 1e-3);
  CHECK_NEAR(s0.height_px, det.height_px, 1e-4);

  // 未检测到 -> found = false。
  FaceDetection none;
  const FaceState s1 = filter.update(none, 0.033, 0.15f, 3);
  CHECK(!s1.found);

  filter.reset();
  FaceState s2 = filter.update(det, 0.0, 0.15f, 3);
  CHECK_NEAR(s2.cx, det.cx, 1e-4);  // reset 后重新透传
}

// ---------------------------------------------------------------- 多人关联

void testAssociator() {
  FaceAssociator assoc;
  std::vector<Track> tracks;

  // 两人稳定：id 稳定，且与检测顺序无关。
  for (int i = 0; i < 5; ++i) {
    std::vector<FaceDetection> dets;
    if (i % 2 == 0) {
      dets.push_back(makeDet(100.f, 100.f, 50.f, 60.f));
      dets.push_back(makeDet(300.f, 100.f, 50.f, 60.f));
    } else {
      dets.push_back(makeDet(300.f, 100.f, 50.f, 60.f));
      dets.push_back(makeDet(100.f, 100.f, 50.f, 60.f));
    }
    tracks = assoc.update(dets, i * 0.033);
  }
  CHECK(tracks.size() == 2);
  int id_left = -1;
  int id_right = -1;
  for (const Track& tr : tracks) {
    if (tr.det.cx < 200.f) id_left = tr.id;
    if (tr.det.cx > 200.f) id_right = tr.id;
  }
  CHECK(id_left > 0 && id_right > 0 && id_left != id_right);

  // 第三人出现 -> 新 id。
  std::vector<FaceDetection> three;
  three.push_back(makeDet(100.f, 100.f, 50.f, 60.f));
  three.push_back(makeDet(300.f, 100.f, 50.f, 60.f));
  three.push_back(makeDet(500.f, 300.f, 40.f, 50.f));
  tracks = assoc.update(three, 0.2);
  CHECK(tracks.size() == 3);

  // 一人消失：先计入丢失，超过 max_missed 后剔除。
  std::vector<FaceDetection> two;
  two.push_back(makeDet(100.f, 100.f, 50.f, 60.f));
  two.push_back(makeDet(300.f, 100.f, 50.f, 60.f));
  for (int i = 0; i < 4; ++i) tracks = assoc.update(two, 0.3 + i * 0.033);
  bool has_missing = false;
  for (const Track& tr : tracks) {
    if (tr.missed > 0) has_missing = true;
  }
  CHECK(has_missing);
  for (int i = 0; i < 12; ++i) tracks = assoc.update(two, 0.5 + i * 0.033);
  CHECK(tracks.size() == 2);

  // 位置跳变过大 -> 不关联，生成新轨迹（不做身份识别）。
  assoc.reset();
  tracks = assoc.update({makeDet(100.f, 100.f, 50.f, 60.f)}, 0.0);
  CHECK(tracks.size() == 1);
  const int first_id = tracks[0].id;
  tracks = assoc.update({makeDet(600.f, 500.f, 50.f, 60.f)}, 0.033);
  CHECK(tracks.size() == 2);
  bool new_id = false;
  for (const Track& tr : tracks) {
    if (tr.id != first_id) new_id = true;
  }
  CHECK(new_id);

  // 尺度突变过大 -> 不关联。
  assoc.reset();
  tracks = assoc.update({makeDet(100.f, 100.f, 50.f, 60.f)}, 0.0);
  tracks = assoc.update({makeDet(102.f, 101.f, 400.f, 480.f)}, 0.033);
  CHECK(tracks.size() == 2);

  // 空输入。
  assoc.reset();
  tracks = assoc.update({}, 0.0);
  CHECK(tracks.empty());
}

// ---------------------------------------------------------------- 质量与隐私

void testQuality() {
  QualityController q;
  CHECK(!q.allowDegrade());
  CHECK(q.level() == QualityLevel::Full);
  CHECK_NEAR(q.particleScale(), 1.f, 1e-6);
  for (int i = 0; i < 200; ++i) q.update(80.0);  // 极慢帧也不降级
  CHECK(q.level() == QualityLevel::Full);
  CHECK_NEAR(q.particleScale(), 1.f, 1e-6);
  CHECK(!q.degraded());

  QualityParams allow;
  allow.allow_degrade = true;
  allow.hysteresis_frames = 10;
  QualityController d(allow);
  d.update(40.0);
  for (int i = 0; i < 5; ++i) d.update(40.0);
  CHECK(d.level() == QualityLevel::Full);  // 迟滞：单帧/短时不降级
  for (int i = 0; i < 60; ++i) d.update(40.0);
  CHECK(d.level() != QualityLevel::Full);
  CHECK(d.particleScale() < 1.f);
  CHECK(d.degraded());
  for (int i = 0; i < 400; ++i) d.update(8.0);
  CHECK(d.level() == QualityLevel::Full);  // 恢复
  CHECK_NEAR(d.particleScale(), 1.f, 1e-6);

  d.reset();
  CHECK(d.level() == QualityLevel::Full);
}

void testPrivacy() {
  PrivacyGuard g;
  CHECK(g.maskingEnabled());
  CHECK(!g.recordingActive());
  g.setMaskingEnabled(false);
  CHECK(!g.maskingEnabled());
  g.setMaskingEnabled(true);
  CHECK(g.requestRecordingStart());  // 只能显式开启
  CHECK(g.recordingActive());
  g.stopRecording();
  CHECK(!g.recordingActive());
  // 不变量。
  CHECK(!PrivacyGuard::embeddingsStored());
  CHECK(!PrivacyGuard::rawFramesLogged());
  CHECK(!PrivacyGuard::framesUploaded());
}

// ---------------------------------------------------------------- 效果与合成

void testEffectBasic() {
  const NoiseTexture noise = makeNoise();
  Params p = defaultParams();
  EffectOptions opt;
  opt.seed = 42;
  CameraMaskEffect fx(p, noise, opt);

  FramePacket frame = makeFrame(640, 360, 0.0);
  frame.faces.push_back(makeDet(320.f, 180.f, 120.f, 160.f));

  std::vector<FaceState> faces = fx.updateFaces(frame);
  CHECK(faces.size() == 1);
  CHECK(faces[0].found);
  CHECK(faces[0].track_id > 0);

  for (int i = 0; i < 45; ++i) fx.step(1.0 / 30.0);

  const RenderData rd = fx.buildRenderData(frame, faces);
  CHECK(rd.valid);
  CHECK(!rd.quads.empty());
  CHECK(rd.e0_quads > 0);
  CHECK(rd.e1_quads > 0);
  CHECK(rd.e0_quads <= p.e0_max_particles);
  CHECK(rd.e1_quads <= p.e1_max_particles);
  CHECK(rd.width == 640 && rd.height == 360);
  CHECK(rd.region.x0 >= 0 && rd.region.y0 >= 0);
  CHECK(rd.region.x1 <= 640 && rd.region.y1 <= 360);
  CHECK(!rd.region.empty());
  CHECK_NEAR(rd.tint_strength, 0.f, 1e-9);  // 默认透明观感
  CHECK_NEAR(rd.distortion_tile_px, p.distortion_size, 1e-6);
  CHECK_NEAR(rd.distortion_strength_x,
             p.distortion_multiplier * p.sampled_distort_size_x * 640.f, 1e-3);
  CHECK(rd.quality == QualityLevel::Full);
  CHECK(rd.degrade == kDegradeNone);

  // 四边形矩形有效，且 alpha 在 [0,1]。
  bool quads_ok = true;
  for (const BillboardQuad& q : rd.quads) {
    if (!(q.x1 > q.x0 && q.y1 > q.y0)) quads_ok = false;
    if (q.alpha < 0.f || q.alpha > 1.f) quads_ok = false;
    if (q.emitter != 0 && q.emitter != 1) quads_ok = false;
  }
  CHECK(quads_ok);

  // 遮蔽开关关闭 -> 不产生任何四边形。
  fx.privacy().setMaskingEnabled(false);
  const RenderData off = fx.buildRenderData(frame, faces);
  CHECK(!off.valid);
  CHECK(off.quads.empty());
  fx.privacy().setMaskingEnabled(true);

  // 确定性：同种子、同 dt 序列 -> 完全一致。
  CameraMaskEffect a(p, noise, opt);
  CameraMaskEffect b(p, noise, opt);
  FramePacket f0 = makeFrame(640, 360, 0.0);
  f0.faces.push_back(makeDet(320.f, 180.f, 120.f, 160.f));
  const std::vector<FaceState> fa = a.updateFaces(f0);
  const std::vector<FaceState> fb = b.updateFaces(f0);
  for (int i = 0; i < 30; ++i) {
    a.step(1.0 / 60.0);
    b.step(1.0 / 60.0);
  }
  const RenderData ra = a.buildRenderData(f0, fa);
  const RenderData rb = b.buildRenderData(f0, fb);
  CHECK(ra.quads.size() == rb.quads.size());
  bool identical = ra.quads.size() == rb.quads.size();
  for (size_t i = 0; identical && i < ra.quads.size(); ++i) {
    const BillboardQuad& x = ra.quads[i];
    const BillboardQuad& y = rb.quads[i];
    if (x.emitter != y.emitter || x.x0 != y.x0 || x.y0 != y.y0 || x.x1 != y.x1 || x.y1 != y.y1 ||
        x.frame != y.frame || x.alpha != y.alpha || x.seed != y.seed) {
      identical = false;
    }
  }
  CHECK(identical);

  // reset 后粒子清空。
  fx.reset();
  CHECK(fx.e0ParticleCount() == 0);
  CHECK(fx.e1ParticleCount() == 0);
  CHECK_NEAR(fx.time(), 0.0, 1e-9);
}

void testEffectCompositor() {
  const NoiseTexture noise = makeNoise();
  Params p = defaultParams();
  EffectOptions opt;
  opt.seed = 7;
  CameraMaskEffect fx(p, noise, opt);

  const int w = 640;
  const int h = 360;
  FramePacket frame = makeFrame(w, h, 0.0);
  frame.faces.push_back(makeDet(320.f, 180.f, 120.f, 160.f));
  const std::vector<FaceState> faces = fx.updateFaces(frame);
  for (int i = 0; i < 45; ++i) fx.step(1.0 / 30.0);

  const std::vector<uint8_t> src = makeGrayFrame(w, h, 200);
  std::vector<uint8_t> dst(src.size(), 0);
  RenderStats st;
  fx.renderCpu(frame, faces, src.data(), w * 3, dst.data(), w * 3, &st);

  CHECK(st.e0_quads > 0);
  CHECK(st.e1_quads > 0);
  CHECK(!st.region.empty());
  CHECK(st.cover_area > 0.0);
  CHECK(st.mean_disp > 0.0);
  CHECK(st.max_disp >= st.mean_disp);

  // 遮蔽区外必须与源帧完全一致（无泄漏）。
  long long outside_diff = 0;
  long long inside_diff = 0;
  long long darkened = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3u;
      const bool in_region = x >= st.region.x0 && x < st.region.x1 && y >= st.region.y0 &&
                             y < st.region.y1;
      const bool differs = dst[i] != src[i] || dst[i + 1] != src[i + 1] || dst[i + 2] != src[i + 2];
      if (in_region) {
        if (differs) ++inside_diff;
        if (lumaAt(dst, w, x, y) < lumaAt(src, w, x, y) - 8.f) ++darkened;
      } else if (differs) {
        ++outside_diff;
      }
    }
  }
  CHECK(outside_diff == 0);
  CHECK(inside_diff > 0);
  CHECK(darkened > 0);  // 默认透明观感：黑色压暗块生效

  // 开启色调后，遮蔽区内应出现暖色块（R 明显大于 B）。
  Params tinted = p;
  tinted.tint_strength = 0.85f;
  CameraMaskEffect fx2(tinted, noise, opt);
  FramePacket frame2 = makeFrame(w, h, 0.0);
  frame2.faces.push_back(makeDet(320.f, 180.f, 120.f, 160.f));
  const std::vector<FaceState> faces2 = fx2.updateFaces(frame2);
  for (int i = 0; i < 45; ++i) fx2.step(1.0 / 30.0);
  std::vector<uint8_t> dst2(src.size(), 0);
  RenderStats st2;
  fx2.renderCpu(frame2, faces2, src.data(), w * 3, dst2.data(), w * 3, &st2);
  bool warm_found = false;
  for (int y = st2.region.y0; y < st2.region.y1 && !warm_found; ++y) {
    for (int x = st2.region.x0; x < st2.region.x1; ++x) {
      const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3u;
      if (static_cast<int>(dst2[i + 2]) - static_cast<int>(dst2[i]) > 30) {
        warm_found = true;
        break;
      }
    }
  }
  CHECK(warm_found);

  // 无人脸 -> 输出与源帧一致。
  FramePacket empty = makeFrame(w, h, 1.0);
  const std::vector<FaceState> none = fx.updateFaces(empty);
  CHECK(none.empty());
  CHECK((fx.degradeFlags() & kDegradeFaceLost) != 0u);
  std::vector<uint8_t> dst3(src.size(), 0);
  RenderStats st3;
  fx.renderCpu(empty, none, src.data(), w * 3, dst3.data(), w * 3, &st3);
  CHECK(st3.e0_quads == 0 && st3.e1_quads == 0);
  CHECK(std::memcmp(dst3.data(), src.data(), src.size()) == 0);

  // 帧尺寸非法 -> 源不可用降级。
  FramePacket bad = makeFrame(0, 0, 2.0);
  fx.updateFaces(bad);
  CHECK((fx.degradeFlags() & kDegradeSourceUnavailable) != 0u);

  // 低置信度降级标记。
  FramePacket low = makeFrame(w, h, 3.0);
  low.faces.push_back(makeDet(320.f, 180.f, 120.f, 160.f, 0.f, 0.f, 0.f, 0.1f));
  fx.updateFaces(low);
  CHECK((fx.degradeFlags() & kDegradeLowConfidence) != 0u);
}

void testDegradeAndCoasting() {
  const NoiseTexture noise = makeNoise();
  Params p = defaultParams();

  // 默认不滑行：人脸丢失后立即不遮蔽。
  {
    EffectOptions opt;
    CameraMaskEffect fx(p, noise, opt);
    FramePacket f = makeFrame(640, 360, 0.0);
    f.faces.push_back(makeDet(320.f, 180.f, 120.f, 160.f));
    CHECK(fx.updateFaces(f).size() == 1);
    FramePacket lost = makeFrame(640, 360, 0.033);
    CHECK(fx.updateFaces(lost).empty());
    CHECK((fx.degradeFlags() & kDegradeFaceLost) != 0u);
  }

  // 开启滑行：丢失后 200 ms 内继续遮蔽，并标记轨迹不稳定。
  {
    EffectOptions opt;
    opt.coast_ms = 200.0;
    CameraMaskEffect fx(p, noise, opt);
    FramePacket f = makeFrame(640, 360, 0.0);
    f.faces.push_back(makeDet(320.f, 180.f, 120.f, 160.f));
    CHECK(fx.updateFaces(f).size() == 1);
    FramePacket lost = makeFrame(640, 360, 0.1);
    const std::vector<FaceState> coasted = fx.updateFaces(lost);
    CHECK(coasted.size() == 1);
    CHECK((fx.degradeFlags() & kDegradeTrackingUnstable) != 0u);
    FramePacket long_lost = makeFrame(640, 360, 0.5);
    CHECK(fx.updateFaces(long_lost).empty());
  }

  // 轨迹数超过上限 -> 截断并标记。
  {
    EffectOptions opt;
    opt.quality.max_tracks = 2;
    CameraMaskEffect fx(p, noise, opt);
    FramePacket f = makeFrame(640, 360, 0.0);
    f.faces.push_back(makeDet(100.f, 100.f, 60.f, 80.f));
    f.faces.push_back(makeDet(300.f, 100.f, 60.f, 80.f));
    f.faces.push_back(makeDet(500.f, 100.f, 60.f, 80.f));
    const std::vector<FaceState> faces = fx.updateFaces(f);
    CHECK(faces.size() == 2);
    CHECK((fx.degradeFlags() & kDegradeTrackingUnstable) != 0u);
  }
}

// 合成姿态覆盖测试。
// 冻结规格为 2D 屏幕空间效果，没有厚度与自遮挡，因此不存在深度测试；
// 这里用合成姿态网格验证：遮蔽始终挂在头部、覆盖面部中心、不覆盖躯干。
void testSyntheticPoseCoverage() {
  const NoiseTexture noise = makeNoise();
  Params p = defaultParams();
  EffectOptions opt;
  opt.seed = 2026;

  struct Pose {
    float yaw;
    float pitch;
    float roll;
    float width_px;
  };
  const Pose poses[] = {
      {0.f, 0.f, 0.f, 120.f},    // 正面
      {0.52f, 0.f, 0.f, 120.f},  // 约 30° 侧脸
      {1.05f, 0.f, 0.f, 120.f},  // 约 60° 侧脸
      {0.f, -0.35f, 0.f, 120.f}, // 抬头
      {0.f, 0.35f, 0.f, 120.f},  // 低头
      {0.f, 0.f, 0.4f, 120.f},   // 歪头
      {0.f, 0.f, 0.f, 240.f},    // 近距离
      {0.f, 0.f, 0.f, 60.f},     // 远距离
  };

  const int w = 640;
  const int h = 360;
  const float cx = 320.f;
  const float cy = 180.f;
  long long area_near = 0;
  long long area_far = 0;

  for (const Pose& pose : poses) {
    CameraMaskEffect fx(p, noise, opt);
    FramePacket frame = makeFrame(w, h, 0.0);
    frame.faces.push_back(makeDet(cx, cy, pose.width_px, pose.width_px * 1.33f, pose.yaw,
                                  pose.pitch, pose.roll));
    const std::vector<FaceState> faces = fx.updateFaces(frame);
    CHECK(faces.size() == 1);
    for (int i = 0; i < 60; ++i) fx.step(1.0 / 30.0);
    const RenderData rd = fx.buildRenderData(frame, faces);
    CHECK(rd.valid);
    CHECK(rd.e0_quads > 0);
    CHECK(rd.e1_quads > 0);

    const float ppm = pose.width_px / p.face_width_m;
    // 遮蔽包围盒必须跨过面部中心。
    CHECK(rd.region.x0 < cx && rd.region.x1 > cx);
    CHECK(rd.region.y0 < cy && rd.region.y1 > cy);
    // 只遮头部：范围不超过头部量级（0.32 m 上限，含粒子尺寸与透视余量）。
    const int limit = static_cast<int>(0.32f * ppm * 1.3f) + 8;
    CHECK(rd.region.width() <= limit);
    CHECK(rd.region.height() <= limit);
    // 不覆盖躯干：向下不超过下巴附近的量级。
    const int down_limit = static_cast<int>((0.5f * p.e0_box_y - p.head_offset_y) * ppm * 1.3f) +
                           static_cast<int>(p.e0_size_max * p.e0_size_scale * ppm * 1.3f) + 8;
    CHECK(rd.region.y1 - static_cast<int>(cy) <= down_limit);
    // 遮蔽不能太小以致失去意义。
    CHECK(rd.region.width() >= static_cast<int>(0.05f * ppm));

    if (pose.width_px > 200.f) area_near = rd.region.area();
    if (pose.width_px < 100.f) area_far = rd.region.area();
  }

  // 近距离遮蔽面积应明显大于远距离（尺度随脸宽变化）。
  CHECK(area_near > area_far * 2);
}

// ---------------------------------------------------------------- 监控后期

void testPostFx() {
  const int w = 160;
  const int h = 90;
  Params p = defaultParams();

  // 全部关闭 -> 原样输出。
  {
    std::vector<uint8_t> buf = makeGrayFrame(w, h, 128);
    const std::vector<uint8_t> orig = buf;
    PostFx fx;
    fx.apply(buf.data(), w, h, w * 3, p, 0.5);
    CHECK(std::memcmp(buf.data(), orig.data(), buf.size()) == 0);
  }

  // 扫描线：偶数行变暗；亮带（t=0.5 时位于第 3~26 行）之外保持不变。
  {
    Params q = p;
    q.scanline = 0.5f;
    std::vector<uint8_t> buf = makeGrayFrame(w, h, 200);
    PostFx fx;
    fx.apply(buf.data(), w, h, w * 3, q, 0.5);
    CHECK(buf[0] < 200);                           // 第 0 行（偶数）变暗
    CHECK(buf[static_cast<size_t>(w) * 3u] == 200); // 第 1 行（奇数，且不在亮带内）
  }

  // 暗角：四角比中心暗。
  {
    Params q = p;
    q.vignette = 0.6f;
    std::vector<uint8_t> buf = makeGrayFrame(w, h, 200);
    PostFx fx;
    fx.apply(buf.data(), w, h, w * 3, q, 0.0);
    CHECK(buf[0] < 200);
    const size_t center = (static_cast<size_t>(h / 2) * static_cast<size_t>(w) + static_cast<size_t>(w / 2)) * 3u;
    CHECK(buf[center] >= buf[0]);
  }

  // 色差：R 通道发生水平位移。
  {
    Params q = p;
    q.chroma = 4.f;
    std::vector<uint8_t> buf(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u, 0);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3u;
        buf[i] = 10;       // B
        buf[i + 1] = 20;   // G
        buf[i + 2] = (x == 40) ? 250 : 0;  // R 只有一个亮点
      }
    }
    PostFx fx;
    fx.apply(buf.data(), w, h, w * 3, q, 0.0);
    // np.roll(R, -k)：原 x=40 的亮点移动到 x=36。
    const size_t moved = (static_cast<size_t>(0) * static_cast<size_t>(w) + 36u) * 3u + 2u;
    const size_t original = (static_cast<size_t>(0) * static_cast<size_t>(w) + 40u) * 3u + 2u;
    CHECK(buf[moved] == 250);
    CHECK(buf[original] == 0);
  }

  // 色差取整：2.5 -> 2（五取偶，与 Python round 一致）。
  {
    Params q = p;
    q.chroma = 2.5f;
    std::vector<uint8_t> buf(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u, 0);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3u;
        buf[i] = 10;
        buf[i + 1] = 20;
        buf[i + 2] = (x == 40) ? 250 : 0;
      }
    }
    PostFx fx;
    fx.apply(buf.data(), w, h, w * 3, q, 0.0);
    const size_t moved = (static_cast<size_t>(0) * static_cast<size_t>(w) + 38u) * 3u + 2u;
    const size_t moved3 = (static_cast<size_t>(0) * static_cast<size_t>(w) + 37u) * 3u + 2u;
    CHECK(buf[moved] == 250);
    CHECK(buf[moved3] == 0);
  }

  // 噪点：数值变化但仍在 [0,255]。
  {
    Params q = p;
    q.noise = 0.1f;
    std::vector<uint8_t> buf = makeGrayFrame(w, h, 128);
    const std::vector<uint8_t> orig = buf;
    PostFx fx;
    fx.apply(buf.data(), w, h, w * 3, q, 0.25);
    CHECK(std::memcmp(buf.data(), orig.data(), buf.size()) != 0);
  }

  // 撕裂：整行被循环平移。
  {
    Params q = p;
    q.tear = 1.0f;
    std::vector<uint8_t> buf(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u, 0);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3u;
        buf[i] = static_cast<uint8_t>(x % 251);
        buf[i + 1] = static_cast<uint8_t>(y % 251);
        buf[i + 2] = 7;
      }
    }
    const std::vector<uint8_t> orig = buf;
    PostFx fx;
    fx.apply(buf.data(), w, h, w * 3, q, 0.0);
    CHECK(std::memcmp(buf.data(), orig.data(), buf.size()) != 0);
    bool row_shifted = false;
    for (int y = 0; y < h && !row_shifted; ++y) {
      for (int x = 0; x < w; ++x) {
        const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3u;
        if (buf[i] != orig[i]) {
          row_shifted = true;
          break;
        }
      }
    }
    CHECK(row_shifted);
  }
}

// ---------------------------------------------------------------- JSON

void testJson() {
  JsonValue v;
  std::string err;
  CHECK(parseJson("{\"a\":1,\"b\":[1,2,3],\"c\":\"x\",\"d\":true,\"e\":null}", v, &err));
  CHECK(v.isObject());
  CHECK(v.find("a") != nullptr);
  CHECK_NEAR(v.find("a")->asNumber(0.0), 1.0, 1e-9);
  CHECK(v.find("b")->isArray() && v.find("b")->items.size() == 3);
  CHECK(v.find("c")->asString("") == "x");
  CHECK(v.find("d")->asBool(false));
  CHECK(v.find("e")->isNull());
  CHECK(v.find("missing") == nullptr);

  JsonValue s;
  CHECK(parseJson("\"\\u4e2d\\u6587\"", s, &err));
  CHECK(s.asString("") == "中文");

  JsonValue bad;
  CHECK(!parseJson("{\"a\":}", bad, &err));
  CHECK(!parseJson("[1,2", bad, &err));
  CHECK(!parseJson("", bad, &err));
}

struct TestCase {
  const char* name;
  void (*fn)();
};

// ---------------------------------------------------------------- 取整

void testRounding() {
  // 与 Python round() 一致：五取偶。
  CHECK(roundHalfEven(0.5) == 0);
  CHECK(roundHalfEven(1.5) == 2);
  CHECK(roundHalfEven(2.5) == 2);
  CHECK(roundHalfEven(3.5) == 4);
  CHECK(roundHalfEven(-0.5) == 0);
  CHECK(roundHalfEven(-1.5) == -2);
  CHECK(roundHalfEven(-2.5) == -2);
  CHECK(roundHalfEven(2.4) == 2);
  CHECK(roundHalfEven(2.6) == 3);
  CHECK(roundHalfEven(-2.4) == -2);
  CHECK(roundHalfEven(-2.6) == -3);
  CHECK(roundHalfEven(7.0) == 7);
}

std::string g_spec_path;
std::string g_presets_path;

void testSpecFiles() { testParamsSpecFile(g_spec_path, g_presets_path); }

const TestCase kTests[] = {
    {"curve", testCurve},
    {"rounding", testRounding},
    {"one_euro", testOneEuro},
    {"rng", testRng},
    {"emitter_e0", testEmitterE0},
    {"emitter_e1", testEmitterE1},
    {"mount", testMount},
    {"noise", testNoise},
    {"params_defaults", testParamsDefaults},
    {"params_json", testParamsJson},
    {"params_spec_files", testSpecFiles},
    {"face_state", testFaceState},
    {"associator", testAssociator},
    {"quality", testQuality},
    {"privacy", testPrivacy},
    {"json", testJson},
    {"effect_basic", testEffectBasic},
    {"effect_compositor", testEffectCompositor},
    {"degrade_coasting", testDegradeAndCoasting},
    {"synthetic_pose_coverage", testSyntheticPoseCoverage},
    {"postfx", testPostFx},
};

}  // namespace

int main(int argc, char** argv) {
  std::string only;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--spec" && i + 1 < argc) {
      g_spec_path = argv[++i];
    } else if (arg == "--presets" && i + 1 < argc) {
      g_presets_path = argv[++i];
    } else if (arg == "--only" && i + 1 < argc) {
      only = argv[++i];
    } else if (arg == "--list") {
      for (const TestCase& tc : kTests) std::printf("%s\n", tc.name);
      return 0;
    }
  }

  int failed_tests = 0;
  int ran = 0;
  for (const TestCase& tc : kTests) {
    if (!only.empty() && only != tc.name) continue;
    ++ran;
    g_current = tc.name;
    const int before = g_failures;
    try {
      tc.fn();
    } catch (const std::exception& ex) {
      ++g_failures;
      std::printf("  EXCEPTION [%s]: %s\n", tc.name, ex.what());
    }
    const bool ok = (g_failures == before);
    if (!ok) ++failed_tests;
    std::printf("[%s] %s\n", ok ? " OK " : "FAIL", tc.name);
    std::fflush(stdout);
  }
  std::printf("\n%d 个测试，%d 项检查，%d 项失败\n", ran, g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
