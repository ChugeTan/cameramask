#include "camera_mask/effect.h"

#include <algorithm>
#include <cmath>

namespace camera_mask {
namespace {

void addQuad(RenderData& rd, uint8_t emitter, int track_id, const Projected& pr, float size_w,
             float size_h, int frame, float alpha, float seed, int w, int h) {
  // 取整与参考实现一致（Python round：五取偶）。
  const int pw = std::max(1, static_cast<int>(roundHalfEven(static_cast<double>(size_w))));
  const int ph = std::max(1, static_cast<int>(roundHalfEven(static_cast<double>(size_h))));
  const int x0 = std::max(
      0, static_cast<int>(roundHalfEven(static_cast<double>(pr.sx) - static_cast<double>(pw) * 0.5)));
  const int y0 = std::max(
      0, static_cast<int>(roundHalfEven(static_cast<double>(pr.sy) - static_cast<double>(ph) * 0.5)));
  const int x1 = std::min(w, x0 + pw);
  const int y1 = std::min(h, y0 + ph);
  if (x1 <= x0 || y1 <= y0) return;
  BillboardQuad q;
  q.emitter = emitter;
  q.track_id = track_id;
  q.x0 = static_cast<float>(x0);
  q.y0 = static_cast<float>(y0);
  q.x1 = static_cast<float>(x1);
  q.y1 = static_cast<float>(y1);
  q.frame = frame;
  q.alpha = alpha;
  q.seed = seed;
  rd.quads.push_back(q);
  rd.region.include(x0, y0, x1, y1);
  if (emitter == 0) {
    ++rd.e0_quads;
  } else {
    ++rd.e1_quads;
  }
}

}  // namespace

CameraMaskEffect::CameraMaskEffect(const Params& params, const NoiseTexture& noise,
                                   const EffectOptions& options)
    : params_(params),
      options_(options),
      noise_(noise),
      compositor_(noise),
      associator_(options.association),
      quality_(options.quality) {}

void CameraMaskEffect::setOptions(const EffectOptions& o) {
  options_ = o;
  associator_.setParams(o.association);
  quality_.setParams(o.quality);
  for (auto& rt : runtimes_) rt->filter.setParams(o.filter);
}

void CameraMaskEffect::setNoise(const NoiseTexture& noise) {
  noise_ = noise;
  compositor_.setNoise(noise);
}

void CameraMaskEffect::reset() {
  t_ = 0.0;
  degrade_ = kDegradeNone;
  associator_.reset();
  runtimes_.clear();
  compositor_.clearCaches();
  quality_.reset();
}

CameraMaskEffect::Runtime* CameraMaskEffect::findRuntime(int track_id) {
  for (auto& rt : runtimes_) {
    if (rt->id == track_id) return rt.get();
  }
  return nullptr;
}

CameraMaskEffect::Runtime& CameraMaskEffect::ensureRuntime(int track_id) {
  if (Runtime* rt = findRuntime(track_id)) return *rt;
  const uint64_t seed = options_.seed + static_cast<uint64_t>(track_id) * 1000003ULL;
  runtimes_.push_back(std::make_unique<Runtime>(track_id, seed, options_.filter));
  return *runtimes_.back();
}

void CameraMaskEffect::step(double dt) {
  t_ += dt;
  const float pscale = quality_.particleScale();
  for (auto& rt : runtimes_) {
    const float bscale =
        (options_.conservative_when_unstable && rt->unstable) ? options_.conservative_scale : 1.f;
    rt->e0.update(t_, dt, params_, pscale, bscale);
    rt->e1.update(t_, dt, params_, pscale, bscale);
  }
}

std::vector<FaceState> CameraMaskEffect::updateFaces(const FramePacket& frame) {
  degrade_ = kDegradeNone;
  if (frame.width <= 0 || frame.height <= 0) degrade_ |= kDegradeSourceUnavailable;

  std::vector<FaceDetection> dets;
  dets.reserve(frame.faces.size());
  for (const FaceDetection& d : frame.faces) {
    if (d.found && d.width_px > 0.f) dets.push_back(d);
  }

  const std::vector<Track> tracks = associator_.update(dets, frame.timestamp_s);
  for (const Track& tr : tracks) ensureRuntime(tr.id);

  // 清理已消失的轨迹运行时。
  runtimes_.erase(std::remove_if(runtimes_.begin(), runtimes_.end(),
                                 [&](const std::unique_ptr<Runtime>& rt) {
                                   for (const Track& tr : tracks) {
                                     if (tr.id == rt->id) return false;
                                   }
                                   return true;
                                 }),
                  runtimes_.end());

  std::vector<FaceState> out;
  const double t = frame.timestamp_s;
  const float low_conf = quality_.params().low_confidence;
  for (const Track& tr : tracks) {
    Runtime* rt = findRuntime(tr.id);
    if (!rt) continue;
    if (tr.missed == 0) {
      FaceState s = rt->filter.update(tr.det, t, params_.face_width_m, tr.id);
      rt->last_state = s;
      rt->has_state = s.found;
      rt->last_seen_s = t;
      rt->unstable = false;
      if (tr.det.score < low_conf) degrade_ |= kDegradeLowConfidence;
      if (s.found) out.push_back(s);
    } else {
      rt->unstable = true;
      const bool coasting = options_.coast_ms > 0.0 && rt->has_state &&
                            (t - rt->last_seen_s) * 1000.0 <= options_.coast_ms;
      if (coasting) {
        degrade_ |= kDegradeTrackingUnstable;
        out.push_back(rt->last_state);
      }
    }
  }

  const int max_tracks = std::max(1, quality_.maxTracks());
  if (static_cast<int>(out.size()) > max_tracks) {
    out.resize(static_cast<size_t>(max_tracks));
    degrade_ |= kDegradeTrackingUnstable;  // 超出上限的人脸未被遮蔽
  }

  if (out.empty()) degrade_ |= kDegradeFaceLost;
  if (quality_.degraded()) degrade_ |= kDegradeQualityReduced;
  return out;
}

void CameraMaskEffect::injectFaces(const std::vector<FaceState>& faces) {
  degrade_ = kDegradeNone;
  for (const FaceState& fs : faces) {
    if (fs.track_id < 0) continue;
    Runtime& rt = ensureRuntime(fs.track_id);
    rt.last_state = fs;
    rt.has_state = fs.found;
    rt.unstable = false;
    rt.last_seen_s = t_;
  }
  if (faces.empty()) degrade_ |= kDegradeFaceLost;
  if (quality_.degraded()) degrade_ |= kDegradeQualityReduced;
}

RenderData CameraMaskEffect::buildRenderData(const FramePacket& frame,
                                             const std::vector<FaceState>& faces) {
  RenderData rd;
  rd.width = frame.width;
  rd.height = frame.height;
  rd.quality = quality_.level();
  rd.degrade = degrade_;

  const int w = frame.width;
  const int h = frame.height;
  rd.distortion_tile_px = params_.distortion_size;
  rd.distortion_strength_x =
      params_.distortion_multiplier * params_.sampled_distort_size_x * static_cast<float>(w);
  rd.distortion_strength_y =
      params_.distortion_multiplier * params_.sampled_distort_size_y * static_cast<float>(h);
  rd.use_reveal_mask = params_.use_reveal_mask;
  rd.block_px = params_.block_px;
  rd.lines_distortion = params_.lines_distortion;
  rd.lines_size = params_.lines_size;
  rd.e0_subuv = params_.e0_subuv;
  rd.e0_threshold = params_.e0_no_alpha_on_texture;
  rd.e0_alpha_exponent = params_.e0_alpha_exponent;
  rd.e0_max_alpha = params_.e0_max_alpha;
  parseHexColor(params_.tint_color, rd.tint_r, rd.tint_g, rd.tint_b);
  rd.tint_strength = params_.tint_strength;

  if (w <= 0 || h <= 0) return rd;
  if (!privacy_.maskingEnabled()) return rd;

  for (const FaceState& fs : faces) {
    if (!fs.found || fs.px_per_m <= 0.f) continue;
    Runtime* rt = findRuntime(fs.track_id);
    if (!rt) continue;
    float rot[9];
    headRotation(fs.yaw, fs.pitch, fs.roll, rot);
    const float ppm = fs.px_per_m;

    if (params_.e0_enabled) {
      for (const Particle& q : rt->e0.particles()) {
        const double life = q.life > 1e-6f ? static_cast<double>(q.life) : 1e-6;
        const double age = (t_ - q.birth) / life;
        if (age < 0.0 || age > 1.0) continue;
        const Projected pr = projectParticle(q, rot, params_, fs.cx, fs.cy, ppm);
        addQuad(rd, 0, fs.track_id, pr, q.sx * ppm * pr.persp, q.sy * ppm * pr.persp, q.frame, 1.f,
                q.seed, w, h);
      }
    }

    if (params_.e1_enabled) {
      for (const Particle& q : rt->e1.particles()) {
        const double life = q.life > 1e-6f ? static_cast<double>(q.life) : 1e-6;
        const double age = (t_ - q.birth) / life;
        if (age < 0.0 || age > 1.0) continue;
        const float alpha =
            curveValue(params_.e1_alpha_curve, static_cast<float>(age)) * params_.use_reveal_mask;
        if (alpha <= 0.f) continue;
        const Projected pr = projectParticle(q, rot, params_, fs.cx, fs.cy, ppm);
        addQuad(rd, 1, fs.track_id, pr, q.sx * ppm * pr.persp, q.sy * ppm * pr.persp, 0, alpha,
                q.seed, w, h);
      }
    }
  }

  rd.valid = !rd.quads.empty();
  return rd;
}

void CameraMaskEffect::renderCpu(const FramePacket& frame, const std::vector<FaceState>& faces,
                                 const uint8_t* src, int src_stride, uint8_t* dst, int dst_stride,
                                 RenderStats* stats) {
  const RenderData rd = buildRenderData(frame, faces);
  compositor_.render(src, frame.width, frame.height, src_stride, rd, dst, dst_stride, stats);
}

int CameraMaskEffect::e0ParticleCount() const {
  int n = 0;
  for (const auto& rt : runtimes_) n += static_cast<int>(rt->e0.particles().size());
  return n;
}

int CameraMaskEffect::e1ParticleCount() const {
  int n = 0;
  for (const auto& rt : runtimes_) n += static_cast<int>(rt->e1.particles().size());
  return n;
}

}  // namespace camera_mask
