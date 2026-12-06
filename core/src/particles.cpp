#include "camera_mask/particles.h"

#include <algorithm>
#include <cmath>

namespace camera_mask {
namespace {

uint64_t kMultiplier = 6364136223846793005ULL;

}  // namespace

Rng::Rng(uint64_t seed, uint64_t stream) {
  state_ = 0ULL;
  inc_ = (stream << 1u) | 1ULL;
  nextU32();
  state_ += seed;
  nextU32();
}

uint32_t Rng::nextU32() {
  const uint64_t old = state_;
  state_ = old * kMultiplier + inc_;
  const uint32_t xorshifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
  const uint32_t rot = static_cast<uint32_t>(old >> 59u);
  return (xorshifted >> rot) | (xorshifted << ((32u - rot) & 31u));
}

float Rng::uniform() {
  // 取高 24 位，保证 [0,1) 且精度足够。
  return static_cast<float>(nextU32() >> 8u) * (1.0f / 16777216.0f);
}

float Rng::uniform(float lo, float hi) { return lo + (hi - lo) * uniform(); }

int Rng::uniformInt(int lo, int hi) {
  if (hi <= lo) return lo;
  const int span = hi - lo + 1;
  const int v = lo + static_cast<int>(uniform() * static_cast<float>(span));
  return std::min(hi, std::max(lo, v));
}

Emitter::Emitter(int kind, uint64_t seed) : kind_(kind), rng_(seed, static_cast<uint64_t>(kind) + 1ULL) {}

void Emitter::clear() {
  particles_.clear();
  acc_ = 0.0;
}

void Emitter::update(double t, double dt, const Params& p, float particle_scale, float box_scale) {
  const bool is_e0 = (kind_ == 0);
  const bool enabled = is_e0 ? p.e0_enabled : p.e1_enabled;
  if (!enabled) {
    clear();
    return;
  }

  double rate = 0.0;
  int max_particles = 0;
  if (is_e0) {
    const double dur = p.e0_emitter_duration > 1e-6f ? static_cast<double>(p.e0_emitter_duration) : 1e-6;
    double phase = std::fmod(t, dur) / dur;
    if (phase < 0.0) phase += 1.0;
    rate = static_cast<double>(curveValue(p.e0_birth_curve, static_cast<float>(phase)));
    max_particles = p.e0_max_particles;
  } else {
    rate = static_cast<double>(p.e1_birth_rate);
    max_particles = p.e1_max_particles;
  }
  if (particle_scale < 1.f) {
    rate *= static_cast<double>(particle_scale);
    max_particles = static_cast<int>(std::lround(static_cast<double>(max_particles) * particle_scale));
  }
  if (max_particles < 0) max_particles = 0;

  acc_ += rate * dt;
  while (acc_ >= 1.0) {
    acc_ -= 1.0;
    if (static_cast<int>(particles_.size()) >= max_particles) continue;
    Particle q;
    if (is_e0) {
      const float size = rng_.uniform(p.e0_size_min, p.e0_size_max) * p.e0_size_scale;
      q.frame = rng_.uniformInt(0, p.e0_frame_max);
      q.x = rng_.uniform(-0.5f, 0.5f) * p.e0_box_x * box_scale;
      q.y = rng_.uniform(-0.5f, 0.5f) * p.e0_box_y * box_scale;
      q.z = rng_.uniform(-0.5f, 0.5f) * p.e0_box_z * box_scale;
      q.birth = t;
      q.life = rng_.uniform(p.e0_life_min, p.e0_life_max);
      q.sx = size;
      q.sy = size;
      q.seed = rng_.uniform(-1.f, 1.f);
    } else {
      q.x = rng_.uniform(-0.5f, 0.5f) * p.e1_box_x * box_scale;
      q.y = rng_.uniform(-0.5f, 0.5f) * p.e1_box_y * box_scale;
      q.z = rng_.uniform(-0.5f, 0.5f) * p.e1_box_z * box_scale;
      q.birth = t;
      q.life = rng_.uniform(p.e1_life_min, p.e1_life_max);
      q.sx = rng_.uniform(p.e1_size_min_x, p.e1_size_max_x) * p.e1_size_scale;
      q.sy = rng_.uniform(p.e1_size_min_y, p.e1_size_max_y) * p.e1_size_scale;
      q.frame = 0;
      q.seed = rng_.uniform(-1.f, 1.f);
    }
    particles_.push_back(q);
  }

  // 与参考实现一致：先发射，再按寿命剔除。
  particles_.erase(std::remove_if(particles_.begin(), particles_.end(),
                                  [t](const Particle& q) { return (t - q.birth) >= static_cast<double>(q.life); }),
                   particles_.end());
}

}  // namespace camera_mask
