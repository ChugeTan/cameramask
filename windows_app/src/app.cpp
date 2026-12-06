#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>

#include "camera_mf.h"
#include "camera_mask/file_io.h"
#include "camera_mask/json.h"
#include "gpu_mask.h"
#include "pipeline.h"
#include "recorder_mf.h"
#include "renderer_d3d11.h"
#include "wic_image.h"

namespace camera_mask_win {
namespace {

using camera_mask_host::EffectPipeline;
using camera_mask_host::FrameResult;
using camera_mask_host::PipelineConfig;

void bgraToBgr(const uint8_t* src, int width, int height, int stride, std::vector<uint8_t>& dst) {
  dst.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 3u);
  for (int y = 0; y < height; ++y) {
    const uint8_t* s = src + static_cast<size_t>(y) * static_cast<size_t>(stride);
    uint8_t* d = dst.data() + static_cast<size_t>(y) * static_cast<size_t>(width) * 3u;
    for (int x = 0; x < width; ++x) {
      d[x * 3 + 0] = s[x * 4 + 0];
      d[x * 3 + 1] = s[x * 4 + 1];
      d[x * 3 + 2] = s[x * 4 + 2];
    }
  }
}

void bgrToBgra(const uint8_t* src, int width, int height, std::vector<uint8_t>& dst) {
  dst.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
  for (int y = 0; y < height; ++y) {
    const uint8_t* s = src + static_cast<size_t>(y) * static_cast<size_t>(width) * 3u;
    uint8_t* d = dst.data() + static_cast<size_t>(y) * static_cast<size_t>(width) * 4u;
    for (int x = 0; x < width; ++x) {
      d[x * 4 + 0] = s[x * 3 + 0];
      d[x * 4 + 1] = s[x * 3 + 1];
      d[x * 4 + 2] = s[x * 3 + 2];
      d[x * 4 + 3] = 255;
    }
  }
}

std::string narrowUtf8(const std::wstring& w) {
  if (w.empty()) return std::string();
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0,
                                    nullptr, nullptr);
  if (n <= 0) return std::string();
  std::string s(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &s[0], n, nullptr,
                      nullptr);
  return s;
}

// 噪声纹理读取与一级倍率映射已移入共享宿主库 host/（noise_io / param_access），
// Windows 与 Android 共用同一份实现。

std::wstring widen(const std::string& s) {
  if (s.empty()) return std::wstring();
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (n <= 0) return std::wstring();
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
  return w;
}

}  // namespace

struct App::Impl {
  AppConfig config;
  HWND hwnd = nullptr;

  MfCapture capture;
  D3dRenderer renderer;
  MfRecorder recorder;
  GpuMaskRenderer gpu;
  bool gpu_ready = false;
  int gpu_fallbacks = 0;
  int parity_frames = 0;
  int parity_done = 0;
  double parity_max_diff = 0.0;
  double parity_sum_diff = 0.0;
  long long parity_pixels = 0;
  long long parity_gt8 = 0;
  long long parity_gt64 = 0;
  int reopen_count = 0;
  int device_recreate_count = 0;
  bool exporting = false;
  bool export_finished = false;
  long long export_frames = 0;
  double export_total = 0.0;
  bool pending_export = false;
  std::wstring pending_export_path;
  int parity_bbox[4] = {0, 0, 0, 0};
  std::wstring parity_diff_path;
  std::string gpu_last_error;
  // 共享宿主流水线：检测 + 核心 + 参数（Windows 与 Android 共用）。
  std::unique_ptr<EffectPipeline> pipeline;

  VideoFrame frame;
  std::vector<uint8_t> bgr_src;
  std::vector<uint8_t> bgr_out;
  std::vector<uint8_t> bgra_out;

  double last_time = 0.0;
  double fps = 0.0;
  double last_device_scan = 0.0;
  int frames = 0;
  bool face_found = false;
  int e0 = 0;
  int e1 = 0;
  camera_mask::RectI region;
  std::wstring source_name;
  std::string last_error;
  std::vector<CaptureDeviceInfo> devices;
};

App::App() : impl_(new Impl()) {}

App::~App() { shutdown(); }

bool App::init(HWND hwnd, const AppConfig& config, std::string* error) {
  impl_->config = config;
  impl_->hwnd = hwnd;

  // 共享宿主流水线：检测器、噪声纹理、参数与预设（与 Android 共用同一份实现）。
  PipelineConfig pc;
  pc.model_path = narrowUtf8(config.model_path);
  pc.calibration_path = config.calib_path;
  pc.noise_path = narrowUtf8(config.noise_path);
  pc.params_path = config.params_path;
  pc.presets_path = config.presets_path;
  impl_->pipeline.reset(new EffectPipeline());
  if (!impl_->pipeline->init(pc, error)) return false;
  impl_->pipeline->setMaskEnabled(mask_enabled_);

  // 采集
  if (!openCapture(error)) return false;

  // 呈现
  RECT rc = {};
  GetClientRect(hwnd, &rc);
  const int cw = std::max(1, static_cast<int>(rc.right - rc.left));
  const int ch = std::max(1, static_cast<int>(rc.bottom - rc.top));
  if (!impl_->renderer.init(hwnd, cw, ch, error)) return false;

  if (config.use_gpu) {
    std::string gerr;
    impl_->gpu_ready = impl_->gpu.init(impl_->renderer.device(), impl_->renderer.context(), &gerr);
    if (!impl_->gpu_ready) impl_->gpu_last_error = gerr;
  }
  return true;
}

void App::shutdown() {
  if (!impl_) return;
  impl_->recorder.stop();
  impl_->capture.close();
  impl_->renderer.shutdown();
  impl_->pipeline.reset();
  impl_->hwnd = nullptr;
}

bool App::openCapture(std::string* error) {
  impl_->capture.close();
  if (!impl_->config.file_path.empty() && impl_->config.device_index < 0) {
    if (!impl_->capture.openFile(impl_->config.file_path, error)) return false;
    impl_->source_name = impl_->config.file_path;
  } else {
    impl_->devices = MfCapture::enumerateDevices();
    if (impl_->devices.empty()) {
      if (error) *error = "没有找到摄像头设备";
      return false;
    }
    const int idx = std::min(std::max(0, impl_->config.device_index),
                             static_cast<int>(impl_->devices.size()) - 1);
    if (!impl_->capture.openDevice(impl_->devices[static_cast<size_t>(idx)],
                                   impl_->config.preferred_width, impl_->config.preferred_height,
                                   error)) {
      return false;
    }
    impl_->source_name = impl_->devices[static_cast<size_t>(idx)].friendly_name;
  }
  impl_->last_time = 0.0;
  if (impl_->pipeline) impl_->pipeline->reset();
  return true;
}

void App::setSimple(const SimpleControls& simple) {
  if (impl_->pipeline) impl_->pipeline->setSimple(simple);
}

const SimpleControls& App::simple() const {
  static const SimpleControls fallback;
  return impl_->pipeline ? impl_->pipeline->simple() : fallback;
}

void App::reloadParams(const std::string& path, std::string* error) {
  std::string text;
  if (!camera_mask::readTextFile(path, text, error)) return;
  if (impl_->pipeline) impl_->pipeline->importParamsJson(text, error);
}

void App::resetEffect() {
  if (impl_->pipeline) impl_->pipeline->reset();
}

const camera_mask::Params& App::baseParams() const {
  static const camera_mask::Params fallback = camera_mask::defaultParams();
  return impl_->pipeline ? impl_->pipeline->baseParams() : fallback;
}

const camera_mask::Params& App::effectiveParams() const {
  static const camera_mask::Params fallback = camera_mask::defaultParams();
  return impl_->pipeline ? impl_->pipeline->effectiveParams() : fallback;
}

bool App::setBaseParam(const std::string& name, double value) {
  return impl_->pipeline && impl_->pipeline->setBaseParam(name, value);
}

bool App::getBaseParam(const std::string& name, double* value) const {
  return impl_->pipeline && impl_->pipeline->getBaseParam(name, value);
}

void App::setTintStrength(float strength) {
  if (impl_->pipeline) impl_->pipeline->setTintStrength(strength);
}

void App::setTintColor(const std::string& hex) {
  if (impl_->pipeline) impl_->pipeline->setTintColor(hex);
}

void App::setHud(bool on) {
  if (impl_->pipeline) impl_->pipeline->setHud(on);
}

bool App::hud() const { return impl_->pipeline && impl_->pipeline->hud(); }

bool App::loadPresets(const std::string& path, std::string* error) {
  return impl_->pipeline && impl_->pipeline->loadPresetsFile(path, error);
}

const std::vector<std::pair<std::string, camera_mask::Params>>& App::presets() const {
  static const std::vector<std::pair<std::string, camera_mask::Params>> empty;
  return impl_->pipeline ? impl_->pipeline->presets() : empty;
}

bool App::applyPreset(const std::string& name, std::string* error) {
  return impl_->pipeline && impl_->pipeline->applyPreset(name, error);
}

void App::resetParams() {
  if (impl_->pipeline) impl_->pipeline->resetParams();
}

bool App::exportParams(const std::string& path, std::string* error) const {
  if (!impl_->pipeline) {
    if (error) *error = "流水线未初始化";
    return false;
  }
  return camera_mask::writeTextFile(path, impl_->pipeline->exportParamsJson(), error);
}

bool App::importParams(const std::string& path, std::string* error) {
  std::string text;
  if (!camera_mask::readTextFile(path, text, error)) return false;
  return impl_->pipeline && impl_->pipeline->importParamsJson(text, error);
}

bool App::tick() {
  if (quit_) return false;

  // 设备热插拔：每秒扫描一次设备列表。
  const double now_s = static_cast<double>(GetTickCount64()) * 1e-3;
  if (now_s - impl_->last_device_scan > 1.0) {
    impl_->last_device_scan = now_s;
    if (impl_->config.file_path.empty() || impl_->config.device_index >= 0) {
      std::vector<CaptureDeviceInfo> devices = MfCapture::enumerateDevices();
      const size_t before = impl_->devices.size();
      impl_->devices = devices;
      if (devices.size() != before) need_reopen_ = true;
    }
  }

  if (need_reopen_) {
    need_reopen_ = false;
    std::string err;
    if (!openCapture(&err)) {
      impl_->last_error = err;
      Sleep(200);
      return true;
    }
    impl_->reopen_count += 1;
    impl_->last_error.clear();
  }

  if (!impl_->capture.isOpen()) {
    std::string err;
    if (!openCapture(&err)) {
      impl_->last_error = err;
      Sleep(200);
      return true;
    }
    impl_->reopen_count += 1;
  }

  const MfCapture::ReadResult r = impl_->capture.readFrame(impl_->frame);
  switch (r) {
    case MfCapture::ReadResult::Ok:
      break;
    case MfCapture::ReadResult::NoSample:
      Sleep(1);
      return true;
    case MfCapture::ReadResult::EndOfStream:
      if (impl_->exporting) {
        // 模式①：导出到结尾即完成。
        impl_->recorder.stop();
        impl_->exporting = false;
        impl_->export_finished = true;
        impl_->last_error.clear();
        return true;
      }
      if (!impl_->config.file_path.empty()) {
        need_reopen_ = true;  // 视频文件循环播放
        return true;
      }
      impl_->last_error = "采集流结束";
      need_reopen_ = true;
      return true;
    case MfCapture::ReadResult::DeviceRemoved:
      impl_->last_error = "设备已移除，尝试重新打开";
      need_reopen_ = true;
      return true;
    case MfCapture::ReadResult::Error:
      impl_->last_error = impl_->capture.lastError();
      need_reopen_ = true;
      return true;
  }

  processFrame();
  return true;
}

void App::processFrame() {
  VideoFrame& frame = impl_->frame;
  const int w = frame.width;
  const int h = frame.height;
  if (w <= 0 || h <= 0) return;

  // 导出请求在拿到实际帧（尺寸、帧率）之后启动。
  if (impl_->pending_export && !impl_->exporting) {
    impl_->pending_export = false;
    std::string err;
    if (!startExport(impl_->pending_export_path, &err)) {
      impl_->last_error = "无法开始导出: " + err;
    }
  }

  bgraToBgr(frame.bgra.data(), w, h, frame.stride, impl_->bgr_src);

  // 检测 + 关联 + 滤波 + 粒子 + RenderData（共享宿主流水线，与 Android 同一份实现）。
  const double now = static_cast<double>(frame.timestamp_100ns) * 1e-7;
  const FrameResult fr =
      impl_->pipeline ? impl_->pipeline->process(impl_->bgr_src.data(), w, h, w * 3, now)
                      : FrameResult();
  const double dt = fr.dt > 0.0 ? fr.dt : 1.0 / 30.0;
  impl_->last_time = impl_->pipeline ? impl_->pipeline->time() : now;

  const camera_mask::RenderData& rd = fr.render;
  camera_mask::RenderStats stats;
  impl_->bgr_out.resize(impl_->bgr_src.size());
  const camera_mask::Params params =
      impl_->pipeline ? impl_->pipeline->effectiveParams() : camera_mask::defaultParams();
  const bool postfx_active = params.scanline > 0.f || params.chroma > 0.f ||
                             params.noise > 0.f || params.vignette > 0.f || params.tear > 0.f;
  bool used_gpu = false;

  if (fr.masked && impl_->pipeline) {
    // GPU 路径：监控后期在 CPU 上做，启用后期时回退 CPU 合成，保证语义一致。
    if (impl_->gpu_ready && !postfx_active) {
      std::string gerr;
      if (impl_->gpu.render(frame.bgra.data(), w, h, frame.stride, rd, impl_->pipeline->noise(),
                            params, impl_->bgra_out, &gerr)) {
        used_gpu = true;
        impl_->region = rd.region;
      } else {
        impl_->gpu_fallbacks += 1;
        impl_->gpu_last_error = gerr;
      }
    }
    if (!used_gpu) {
      impl_->pipeline->renderCpu(impl_->bgr_src.data(), w, h, w * 3, impl_->bgr_out.data(), w * 3,
                                 rd, &stats);
    }

    // 一致性自检：同一份 RenderData 再走一次 CPU 合成并比较像素差。
    if (impl_->parity_frames > 0 && used_gpu) {
      std::vector<uint8_t> cpu_bgra;
      impl_->pipeline->renderCpu(impl_->bgr_src.data(), w, h, w * 3, impl_->bgr_out.data(), w * 3,
                                 rd, &stats);
      bgrToBgra(impl_->bgr_out.data(), w, h, cpu_bgra);
      const size_t n = std::min(cpu_bgra.size(), impl_->bgra_out.size());
      double max_diff = 0.0;
      double sum = 0.0;
      for (size_t i = 0; i < n; ++i) {
        const double d = std::fabs(static_cast<double>(cpu_bgra[i]) -
                                   static_cast<double>(impl_->bgra_out[i]));
        sum += d;
        if (d > max_diff) max_diff = d;
      }
      // 逐像素最大通道差：统计 >8 的像素数量与包围盒，首帧写出差异图。
      for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
          const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) +
                            static_cast<size_t>(x)) * 4u;
          int dmax = 0;
          for (int c = 0; c < 4; ++c) {
            dmax = std::max(dmax, std::abs(static_cast<int>(cpu_bgra[i + c]) -
                                           static_cast<int>(impl_->bgra_out[i + c])));
          }
          if (dmax > 8) {
            impl_->parity_gt8 += 1;
            if (dmax > 64) impl_->parity_gt64 += 1;
            if (impl_->parity_gt8 == 1) {
              impl_->parity_bbox[0] = x;
              impl_->parity_bbox[1] = y;
              impl_->parity_bbox[2] = x;
              impl_->parity_bbox[3] = y;
            } else {
              impl_->parity_bbox[0] = std::min(impl_->parity_bbox[0], x);
              impl_->parity_bbox[1] = std::min(impl_->parity_bbox[1], y);
              impl_->parity_bbox[2] = std::max(impl_->parity_bbox[2], x);
              impl_->parity_bbox[3] = std::max(impl_->parity_bbox[3], y);
            }
          }
        }
      }
      if (impl_->parity_done == 0 && !impl_->parity_diff_path.empty()) {
        Image diff;
        diff.width = w;
        diff.height = h;
        diff.bgr.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u);
        for (int y = 0; y < h; ++y) {
          for (int x = 0; x < w; ++x) {
            const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) +
                              static_cast<size_t>(x)) * 4u;
            int dmax = 0;
            for (int c = 0; c < 3; ++c) {
              dmax = std::max(dmax, std::abs(static_cast<int>(cpu_bgra[i + c]) -
                                             static_cast<int>(impl_->bgra_out[i + c])));
            }
            const uint8_t v = static_cast<uint8_t>(std::min(255, dmax * 4));
            uint8_t* p = &diff.bgr[(static_cast<size_t>(y) * static_cast<size_t>(w) +
                                    static_cast<size_t>(x)) * 3u];
            p[0] = v;
            p[1] = v;
            p[2] = v;
          }
        }
        std::string derr;
        saveImageBgr(impl_->parity_diff_path, diff, &derr);
      }
      impl_->parity_max_diff = std::max(impl_->parity_max_diff, max_diff);
      impl_->parity_sum_diff += sum;
      impl_->parity_pixels += static_cast<long long>(n);
      impl_->parity_done += 1;
      impl_->parity_frames -= 1;
    }
  } else {
    std::memcpy(impl_->bgr_out.data(), impl_->bgr_src.data(), impl_->bgr_src.size());
  }

  if (!used_gpu) {
    // 监控后期（默认全关）
    if (impl_->pipeline) {
      impl_->pipeline->applyPostFx(impl_->bgr_out.data(), w, h, w * 3, impl_->last_time);
    }
    bgrToBgra(impl_->bgr_out.data(), w, h, impl_->bgra_out);
    impl_->region = stats.region;
  }

  // 呈现
  std::string err;
  if (!impl_->renderer.present(impl_->bgra_out.data(), w, h, w * 4, &err)) {
    impl_->last_error = err;
    if (impl_->renderer.deviceLost()) {
      std::string e2;
      if (!impl_->renderer.recreate(&e2)) {
        impl_->last_error = "图形设备重建失败: " + e2;
      } else {
        impl_->device_recreate_count += 1;
        impl_->last_error.clear();
      }
    }
  }

  // 录像（仅在用户显式开始后写入；与预览使用同一份合成结果）
  if (impl_->recorder.isRecording()) {
    std::string rec_err;
    if (!impl_->recorder.writeFrame(impl_->bgra_out.data(), w, h, w * 4, &rec_err)) {
      impl_->last_error = "录像失败: " + rec_err;
      impl_->recorder.stop();
    }
  }

  impl_->face_found = fr.face_found;
  impl_->e0 = fr.e0_particles;
  impl_->e1 = fr.e1_particles;
  impl_->frames += 1;
  if (impl_->exporting) impl_->export_frames += 1;
  const double inst = 1.0 / dt;
  impl_->fps = impl_->fps > 0.0 ? 0.9 * impl_->fps + 0.1 * inst : inst;
}

void App::toggleMask() {
  mask_enabled_ = !mask_enabled_;
  if (impl_ && impl_->pipeline) impl_->pipeline->setMaskEnabled(mask_enabled_);
}

bool App::gpuEnabled() const { return impl_ && impl_->config.use_gpu; }

bool App::gpuReady() const { return impl_ && impl_->gpu_ready; }

void App::startGpuParity(int frames) {
  if (!impl_) return;
  impl_->parity_frames = std::max(0, frames);
  impl_->parity_done = 0;
  impl_->parity_max_diff = 0.0;
  impl_->parity_sum_diff = 0.0;
  impl_->parity_pixels = 0;
  impl_->parity_gt8 = 0;
  impl_->parity_gt64 = 0;
  impl_->parity_bbox[0] = impl_->parity_bbox[1] = impl_->parity_bbox[2] = impl_->parity_bbox[3] = 0;
}

void App::setGpuParityDiffPath(const std::wstring& path) {
  if (impl_) impl_->parity_diff_path = path;
}

void App::injectCaptureLoss() {
  if (!impl_) return;
  impl_->capture.close();  // 下一帧读取失败 -> 触发重开
}

void App::injectGraphicsDeviceLost() {
  if (!impl_) return;
  impl_->renderer.simulateDeviceLost();
}

int App::reopenCount() const { return impl_ ? impl_->reopen_count : 0; }

int App::deviceRecreateCount() const { return impl_ ? impl_->device_recreate_count : 0; }

std::string App::faultReport() const {
  if (!impl_) return std::string();
  char buf[512];
  snprintf(buf, sizeof(buf),
           "处理帧数: %d\n采集重开次数: %d\n图形设备重建次数: %d\n最近错误: %s\n",
           impl_->frames, impl_->reopen_count, impl_->device_recreate_count,
           impl_->last_error.empty() ? "无" : impl_->last_error.c_str());
  return buf;
}

bool App::gpuParityPassed() const {
  if (!impl_ || !impl_->gpu_ready || impl_->parity_done <= 0) return false;
  if (impl_->gpu_fallbacks > 0) return false;
  const double samples = static_cast<double>(std::max<long long>(1, impl_->parity_pixels));
  const double mean = impl_->parity_sum_diff / samples;
  // 判据：平均差与“差异 >8 / >64 的像素占比”。
  // 最大差在高对比边缘可达上百（两条路径的重采样坐标精度不同：CPU 用 1/32 定点，GPU 用浮点），
  // 因此不作为硬门槛，只在报告中给出。
  const double pixels = samples / 4.0;
  const double frac8 = static_cast<double>(impl_->parity_gt8) / std::max(1.0, pixels);
  const double frac64 = static_cast<double>(impl_->parity_gt64) / std::max(1.0, pixels);
  return mean <= 1.0 && frac8 <= 0.01 && frac64 <= 0.001;
}

std::string App::gpuParityReport() const {
  if (!impl_) return std::string();
  char buf[512];
  const double mean = impl_->parity_pixels > 0
                          ? impl_->parity_sum_diff / static_cast<double>(impl_->parity_pixels)
                          : 0.0;
  snprintf(buf, sizeof(buf),
           "GPU 就绪: %s\n比较帧数: %d\n回退次数: %d\n最大像素差: %.3f\n平均像素差: %.5f\n"
           "差异 >8 的像素数: %lld\n差异 >64 的像素数: %lld\n差异包围盒: [%d,%d,%d,%d]\n"
           "最近错误: %s\n",
           impl_->gpu_ready ? "是" : "否", impl_->parity_done, impl_->gpu_fallbacks,
           impl_->parity_max_diff, mean, impl_->parity_gt8, impl_->parity_gt64,
           impl_->parity_bbox[0], impl_->parity_bbox[1], impl_->parity_bbox[2],
           impl_->parity_bbox[3],
           impl_->gpu_last_error.empty() ? "无" : impl_->gpu_last_error.c_str());
  return buf;
}

void App::onResize(int width, int height) {
  if (!impl_ || width <= 0 || height <= 0) return;
  std::string err;
  if (!impl_->renderer.resize(width, height, &err)) {
    impl_->last_error = err;
    if (impl_->renderer.deviceLost()) {
      std::string e2;
      if (!impl_->renderer.recreate(&e2)) impl_->last_error = "图形设备重建失败: " + e2;
    }
  }
}

int App::framesProcessed() const { return impl_ ? impl_->frames : 0; }

void App::toggleRecord() {
  if (impl_->recorder.isRecording()) {
    impl_->recorder.stop();
    return;
  }
  const int w = impl_->frame.width;
  const int h = impl_->frame.height;
  if (w <= 0 || h <= 0) {
    impl_->last_error = "还没有可录制的画面";
    return;
  }
  std::wstring dir = impl_->config.output_dir;
  if (dir.empty()) dir = L".";
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);

  std::time_t t = std::time(nullptr);
  std::tm tm = {};
  localtime_s(&tm, &t);
  wchar_t name[64];
  wcsftime(name, sizeof(name) / sizeof(name[0]), L"rec_%Y%m%d_%H%M%S.mp4", &tm);
  const std::filesystem::path path = std::filesystem::path(dir) / name;

  std::string err;
  if (!impl_->recorder.start(path.wstring(), w, h, 30, &err)) {
    impl_->last_error = "无法开始录像: " + err;
    return;
  }
  impl_->last_error.clear();
}

bool App::recording() const { return impl_ && impl_->recorder.isRecording(); }

bool App::openVideoFile(const std::wstring& path, std::string* error) {
  if (!impl_) return false;
  impl_->config.file_path = path;
  impl_->config.device_index = -1;
  impl_->exporting = false;
  impl_->export_finished = false;
  impl_->export_frames = 0;
  impl_->pending_export = false;
  return openCapture(error);
}

bool App::openCamera(int device_index, std::string* error) {
  if (!impl_) return false;
  impl_->config.file_path.clear();
  impl_->config.device_index = device_index;
  impl_->exporting = false;
  impl_->export_finished = false;
  impl_->export_frames = 0;
  impl_->pending_export = false;
  return openCapture(error);
}

void App::requestExport(const std::wstring& out_path) {
  if (!impl_) return;
  impl_->pending_export = true;
  impl_->pending_export_path = out_path;
}

bool App::startExport(const std::wstring& out_path, std::string* error) {
  if (!impl_) return false;
  const int w = impl_->frame.width;
  const int h = impl_->frame.height;
  if (w <= 0 || h <= 0) {
    if (error) *error = "还没有可导出的画面";
    return false;
  }
  const double src_fps = impl_->capture.fps();
  const int fps = src_fps > 1.0 ? static_cast<int>(std::lround(src_fps)) : 30;
  if (!impl_->recorder.start(out_path, w, h, fps, error)) return false;
  impl_->exporting = true;
  impl_->export_finished = false;
  impl_->export_frames = 0;
  const double dur = static_cast<double>(impl_->capture.duration100ns()) * 1e-7;
  impl_->export_total = (dur > 0.0 && fps > 0) ? dur * fps : 0.0;
  impl_->last_error.clear();
  return true;
}

bool App::exporting() const { return impl_ && impl_->exporting; }

bool App::exportFinished() const { return impl_ && impl_->export_finished; }

long long App::exportFrames() const { return impl_ ? impl_->export_frames : 0; }

bool App::screenshotTo(const std::wstring& path, std::string* error) {
  if (impl_->bgr_out.empty()) {
    if (error) *error = "还没有可保存的画面";
    return false;
  }
  const int w = impl_->frame.width;
  const int h = impl_->frame.height;
  Image img;
  img.width = w;
  img.height = h;
  img.bgr = impl_->bgr_out;  // WIC 保存需要 BGR8
  std::error_code ec;
  const std::filesystem::path p(path);
  if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
  return saveImageBgr(p.wstring(), img, error);
}

bool App::screenshot(std::string* error) {
  if (impl_->bgr_out.empty()) {
    if (error) *error = "还没有可保存的画面";
    return false;
  }
  std::wstring dir = impl_->config.output_dir;
  if (dir.empty()) dir = L".";
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);

  std::time_t t = std::time(nullptr);
  std::tm tm = {};
  localtime_s(&tm, &t);
  wchar_t name[64];
  wcsftime(name, sizeof(name) / sizeof(name[0]), L"shot_%Y%m%d_%H%M%S.png", &tm);
  const std::filesystem::path path = std::filesystem::path(dir) / name;
  return screenshotTo(path.wstring(), error);
}

std::wstring App::statusText() const {
  wchar_t buf[512];
  const int rw = impl_->region.width();
  const int rh = impl_->region.height();
  swprintf(buf, sizeof(buf) / sizeof(buf[0]),
           L"camera_mask 面部遮蔽 | %dx%d | %.1f fps | 人脸: %s | 粒子: %d + %d | 遮蔽范围: %s | "
           L"遮蔽: %s | 录制: %s",
           impl_->frame.width, impl_->frame.height, impl_->fps,
           impl_->face_found ? L"已跟踪" : L"未检测到", impl_->e0, impl_->e1,
           (rw > 0 && rh > 0) ? L"有" : L"-", mask_enabled_ ? L"开" : L"关",
           impl_->recorder.isRecording() ? L"开" : L"关");
  std::wstring out = buf;
  if (impl_->exporting) {
    wchar_t eb[64];
    if (impl_->export_total > 0.0) {
      swprintf(eb, 64, L" | 导出: %lld/%.0f 帧", impl_->export_frames, impl_->export_total);
    } else {
      swprintf(eb, 64, L" | 导出: %lld 帧", impl_->export_frames);
    }
    out += eb;
  } else if (impl_->export_finished) {
    wchar_t eb[64];
    swprintf(eb, 64, L" | 导出完成: %lld 帧", impl_->export_frames);
    out += eb;
  }
  if (!impl_->last_error.empty()) {
    out += L" | 错误: ";
    out += widen(impl_->last_error);
  }
  return out;
}

}  // namespace camera_mask_win
