// 共享核心门面：把冻结的视觉规格串成一条与平台无关的流水线。
//
//   FramePacket（平台层检测）
//     -> FaceAssociator（位置/尺度关联，不做身份识别）
//     -> FaceStateFilter（One Euro）
//     -> 粒子模拟（每条轨迹一套发射器）
//     -> 头部挂载与投影
//     -> RenderData（公告板四边形 + 失真参数 + 色调）
//     -> GPU 绘制（平台层）或 CpuCompositor（离线回归）
//
// 冻结规格为 2D 屏幕空间效果：不输出法线、高度、深度与面内分块。
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "camera_mask/compositor.h"
#include "camera_mask/face_state.h"
#include "camera_mask/mount.h"
#include "camera_mask/noise.h"
#include "camera_mask/params.h"
#include "camera_mask/particles.h"
#include "camera_mask/privacy.h"
#include "camera_mask/quality.h"
#include "camera_mask/render_data.h"
#include "camera_mask/tracker.h"

namespace camera_mask {

struct EffectOptions {
  FilterParams filter;
  AssociationParams association;
  QualityParams quality;
  // 以下三项默认关闭；开启会改变观感，必须由用户确认后再启用。
  double coast_ms = 0.0;                     // 轨迹丢失后继续遮蔽的时间窗
  bool conservative_when_unstable = false;   // 轨迹不稳定时放大出生盒
  float conservative_scale = 1.25f;
  uint64_t seed = 20261205ULL;
};

class CameraMaskEffect {
 public:
  CameraMaskEffect(const Params& params, const NoiseTexture& noise,
                   const EffectOptions& options = EffectOptions());

  void setParams(const Params& p) { params_ = p; }
  const Params& params() const { return params_; }
  void setOptions(const EffectOptions& o);
  const EffectOptions& options() const { return options_; }
  void setNoise(const NoiseTexture& noise);

  void reset();
  double time() const { return t_; }

  // 推进粒子模拟；dt 为帧间隔（秒）。
  void step(double dt);

  // 关联 + 滤波，返回本帧可用于遮蔽的面部状态。
  std::vector<FaceState> updateFaces(const FramePacket& frame);

  // 平台层已有滤波后的面部状态时可直接注入（跳过关联与滤波）。
  // 用于离线回归与外部跟踪器对接；注入后仍需调用 step() 推进粒子。
  void injectFaces(const std::vector<FaceState>& faces);

  // 由当前粒子状态生成渲染数据。
  RenderData buildRenderData(const FramePacket& frame, const std::vector<FaceState>& faces);

  // CPU 参考路径：生成渲染数据并合成到 dst。
  void renderCpu(const FramePacket& frame, const std::vector<FaceState>& faces, const uint8_t* src,
                 int src_stride, uint8_t* dst, int dst_stride, RenderStats* stats = nullptr);

  CpuCompositor& compositor() { return compositor_; }
  QualityController& quality() { return quality_; }
  const QualityController& quality() const { return quality_; }
  PrivacyGuard& privacy() { return privacy_; }
  const PrivacyGuard& privacy() const { return privacy_; }

  uint32_t degradeFlags() const { return degrade_; }
  int e0ParticleCount() const;
  int e1ParticleCount() const;
  const std::vector<Track>& tracks() const { return associator_.tracks(); }

 private:
  struct Runtime {
    Runtime(int track_id, uint64_t seed, const FilterParams& fp)
        : id(track_id), e0(0, seed), e1(1, seed), filter(fp) {}
    int id = -1;
    Emitter e0;
    Emitter e1;
    FaceStateFilter filter;
    double last_seen_s = 0.0;
    bool has_state = false;
    bool unstable = false;
    FaceState last_state;
  };

  Runtime* findRuntime(int track_id);
  Runtime& ensureRuntime(int track_id);

  Params params_;
  EffectOptions options_;
  NoiseTexture noise_;
  CpuCompositor compositor_;
  FaceAssociator associator_;
  QualityController quality_;
  PrivacyGuard privacy_;
  std::vector<std::unique_ptr<Runtime>> runtimes_;
  double t_ = 0.0;
  uint32_t degrade_ = kDegradeNone;
};

}  // namespace camera_mask
