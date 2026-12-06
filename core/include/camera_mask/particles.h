// CPU 粒子模拟：两个发射器（0 = black_artifacts 块状遮挡，1 = v6_local 屏幕空间失真）。
// 语义与 windows_viewer/effect.py::Emitter 一致，随机数序列由本核心自己的 Rng 产生，
// 因此不追求与参考实现逐粒子一致，只保证分布与时序一致。
#pragma once

#include <cstdint>
#include <vector>

#include "camera_mask/params.h"

namespace camera_mask {

// PCG32：确定性、可复现的随机数发生器。
class Rng {
 public:
  explicit Rng(uint64_t seed = 0x853c49e6748fea9bULL, uint64_t stream = 1ULL);
  uint32_t nextU32();
  float uniform();                      // [0, 1)
  float uniform(float lo, float hi);    // [lo, hi)
  int uniformInt(int lo, int hi);       // 闭区间 [lo, hi]

 private:
  uint64_t state_ = 0;
  uint64_t inc_ = 0;
};

struct Particle {
  float x = 0.f;  // 头部局部坐标（米）
  float y = 0.f;
  float z = 0.f;
  double birth = 0.0;
  float life = 1.f;
  float sx = 0.f;  // 尺寸（米，乘尺寸系数后）
  float sy = 0.f;
  int frame = 0;   // 发射器 0：subUV 帧号
  float seed = 0.f;
};

class Emitter {
 public:
  Emitter(int kind, uint64_t seed);

  int kind() const { return kind_; }
  void clear();
  // particle_scale / box_scale 仅在质量降级或保守覆盖时偏离 1；默认均为 1。
  void update(double t, double dt, const Params& p, float particle_scale = 1.f,
              float box_scale = 1.f);
  const std::vector<Particle>& particles() const { return particles_; }

 private:
  int kind_;
  double acc_ = 0.0;
  Rng rng_;
  std::vector<Particle> particles_;
};

}  // namespace camera_mask
