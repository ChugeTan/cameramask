// Windows 宿主：采集 -> 检测 -> 共享核心 -> CPU 合成 -> D3D11 呈现。
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include "camera_mask/effect.h"
#include "param_access.h"

namespace camera_mask_win {

struct AppConfig {
  std::wstring model_path;   // YuNet ONNX
  std::string calib_path;    // 可选：标定 JSON
  std::string params_path;   // 可选：参数 JSON（缺省用核心冻结默认值）
  std::string presets_path;  // 可选：预设 JSON（spec/presets.json）
  std::wstring noise_path;   // 噪声纹理 PNG
  int device_index = 0;      // < 0 表示使用 file_path
  std::wstring file_path;
  int preferred_width = 1280;
  int preferred_height = 720;
  std::wstring output_dir;   // 截图与录像输出目录
  bool use_gpu = false;      // 使用 GPU 遮蔽渲染（失败时自动回退 CPU 合成）
};

// 一级“简单调节”倍率（与 windows_viewer 的映射一致；定义在共享宿主库 host/ 中）。
using camera_mask_host::SimpleControls;

class App {
 public:
  App();
  ~App();

  bool init(HWND hwnd, const AppConfig& config, std::string* error);
  void shutdown();

  // 处理一帧；返回 false 表示采集结束或无法继续。
  bool tick();

  void toggleMask();
  bool maskEnabled() const { return mask_enabled_; }
  bool screenshot(std::string* error = nullptr);
  bool screenshotTo(const std::wstring& path, std::string* error = nullptr);

  // 录像只能由用户显式开始（快捷键 R）。
  void toggleRecord();
  bool recording() const;

  // ---- 模式切换 ----
  // 模式①：导入视频文件（配合 startExport 离线导出打码后的视频）。
  bool openVideoFile(const std::wstring& path, std::string* error);
  // 模式②：打开摄像头（实时预览 + 实时打码 + R 键录像）。
  bool openCamera(int device_index, std::string* error);
  // 离线导出：按源帧率把打码后的画面写入 MP4，播放到结尾自动完成。
  bool startExport(const std::wstring& out_path, std::string* error);
  // 请求导出：在下一帧画面到达后自动启动（尺寸与帧率需要来自实际帧）。
  void requestExport(const std::wstring& out_path);
  bool exporting() const;
  bool exportFinished() const;
  long long exportFrames() const;

  // ---- GPU 路径 ----
  bool gpuEnabled() const;
  bool gpuReady() const;
  // GPU 与 CPU 合成一致性自检：接下来 frames 帧同时跑两条路径并比较像素差。
  void startGpuParity(int frames);
  void setGpuParityDiffPath(const std::wstring& path);

  // ---- 故障注入（验证用）----
  void injectCaptureLoss();          // 关闭采集，模拟设备移除/连接中断
  void injectGraphicsDeviceLost();   // 模拟图形设备丢失
  int reopenCount() const;
  int deviceRecreateCount() const;
  std::string faultReport() const;
  std::string gpuParityReport() const;
  bool gpuParityPassed() const;

  void setSimple(const SimpleControls& simple);
  const SimpleControls& simple() const;
  void reloadParams(const std::string& path, std::string* error);
  void resetEffect();

  // ---- 参数面板接口 ----
  // 基准参数（未乘一级倍率）；二级“专业参数”编辑的是这一层。
  const camera_mask::Params& baseParams() const;
  const camera_mask::Params& effectiveParams() const;
  // 按字段名读写基准参数；未知字段返回 false。
  bool setBaseParam(const std::string& name, double value);
  bool getBaseParam(const std::string& name, double* value) const;
  void setTintStrength(float strength);
  void setTintColor(const std::string& hex);
  void setHud(bool on);
  bool hud() const;

  // 预设（spec/presets.json）。
  bool loadPresets(const std::string& path, std::string* error);
  const std::vector<std::pair<std::string, camera_mask::Params>>& presets() const;
  bool applyPreset(const std::string& name, std::string* error);
  void resetParams();

  // 参数导入导出（与 spec/default_params.json 兼容）。
  bool exportParams(const std::string& path, std::string* error) const;
  bool importParams(const std::string& path, std::string* error);

  std::wstring statusText() const;
  bool wantsQuit() const { return quit_; }
  void requestQuit() { quit_ = true; }
  void onPowerResume() { need_reopen_ = true; }
  void onDeviceChanged() { need_reopen_ = true; }
  void onResize(int width, int height);
  int framesProcessed() const;

 private:
  struct Impl;
  bool openCapture(std::string* error);
  void processFrame();

  std::unique_ptr<Impl> impl_;
  bool mask_enabled_ = true;
  bool quit_ = false;
  bool need_reopen_ = false;
};

}  // namespace camera_mask_win
