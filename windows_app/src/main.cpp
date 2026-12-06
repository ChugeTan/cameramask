// Windows 宿主入口：Win32 窗口 + 消息循环 + 快捷键 + 参数面板。
//
// 快捷键：
//   空格  开关遮蔽
//   S     截图
//   R     开始/停止录像
//   P     一级“简单调节”面板
//   E     二级“专业参数”面板
//   Q     退出
//
// 命令行：
//   camera_mask_win.exe [--device N] [--file <视频>] [--model <onnx>] [--calib <json>]
//                       [--params <json>] [--presets <json>] [--noise <gray>]
//                       [--width W] [--height H] [--out <目录>]
//                       [--frames N] [--shot <png>] [--record]
//                       [--open-panels] [--selftest]

#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>

#include <cstdio>
#include <filesystem>
#include <string>

#include "app.h"
#include "param_panel.h"

using namespace camera_mask_win;

namespace {

App* g_app = nullptr;
ParamPanel* g_panel = nullptr;
HWND g_hwnd = nullptr;

enum {
  kMenuSimple = 3001,
  kMenuExpert = 3002,
  kMenuQuit = 3003,
  kMenuImportVideo = 3004,
  kMenuOpenCamera = 3005,
};

void updateTitle() {
  if (g_app && g_hwnd) SetWindowTextW(g_hwnd, g_app->statusText().c_str());
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
  switch (msg) {
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    case WM_KEYDOWN:
      if (!g_app) break;
      if (wparam == VK_SPACE) {
        g_app->toggleMask();
        if (g_panel) g_panel->refresh();
      } else if (wparam == 'S') {
        std::string err;
        if (!g_app->screenshot(&err)) {
          MessageBoxA(hwnd, err.c_str(), "截图失败", MB_OK | MB_ICONWARNING);
        }
      } else if (wparam == 'R') {
        g_app->toggleRecord();
      } else if (wparam == 'P') {
        if (g_panel) g_panel->showSimple();
      } else if (wparam == 'E') {
        if (g_panel) g_panel->showExpert();
      } else if (wparam == 'I') {
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(kMenuImportVideo, 0), 0);
      } else if (wparam == 'C') {
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(kMenuOpenCamera, 0), 0);
      } else if (wparam == 'Q') {
        g_app->requestQuit();
      }
      return 0;
    case WM_COMMAND: {
      const int id = static_cast<int>(LOWORD(wparam));
      if (id == kMenuSimple && g_panel) {
        g_panel->showSimple();
        return 0;
      }
      if (id == kMenuExpert && g_panel) {
        g_panel->showExpert();
        return 0;
      }
      if (id == kMenuQuit && g_app) {
        g_app->requestQuit();
        return 0;
      }
      if (id == kMenuImportVideo && g_app) {
        // 模式①：选择视频 -> 选择输出 -> 逐帧打码导出
        wchar_t src[MAX_PATH] = {0};
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = L"视频 (*.mp4;*.mov;*.avi;*.mkv;*.webm)\0*.mp4;*.mov;*.avi;*.mkv;*.webm\0"
                         L"所有文件 (*.*)\0*.*\0";
        ofn.lpstrFile = src;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (!GetOpenFileNameW(&ofn)) return 0;
        std::string err;
        if (!g_app->openVideoFile(src, &err)) {
          MessageBoxA(hwnd, err.c_str(), "打开视频失败", MB_OK | MB_ICONWARNING);
          return 0;
        }
        wchar_t dst[MAX_PATH] = {0};
        OPENFILENAMEW sfn = {};
        sfn.lStructSize = sizeof(sfn);
        sfn.hwndOwner = hwnd;
        sfn.lpstrFilter = L"MP4 (*.mp4)\0*.mp4\0";
        sfn.lpstrFile = dst;
        sfn.nMaxFile = MAX_PATH;
        sfn.lpstrDefExt = L"mp4";
        sfn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        if (!GetSaveFileNameW(&sfn)) return 0;
        g_app->requestExport(dst);
        return 0;
      }
      if (id == kMenuOpenCamera && g_app) {
        // 模式②：摄像头实时预览 + 实时打码（R 键录像）
        std::string err;
        if (!g_app->openCamera(0, &err)) {
          MessageBoxA(hwnd, err.c_str(), "打开摄像头失败", MB_OK | MB_ICONWARNING);
        }
        return 0;
      }
      return 0;
    }
    case WM_SIZE: {
      if (g_app && wparam != SIZE_MINIMIZED) {
        const int w = static_cast<int>(LOWORD(lparam));
        const int h = static_cast<int>(HIWORD(lparam));
        g_app->onResize(w, h);
      }
      return 0;
    }
    case WM_GETMINMAXINFO: {
      MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lparam);
      mmi->ptMinTrackSize.x = 480;
      mmi->ptMinTrackSize.y = 270;
      return 0;
    }
    case WM_POWERBROADCAST:
      if (wparam == PBT_APMRESUMEAUTOMATIC || wparam == PBT_APMRESUMESUSPEND) {
        if (g_app) g_app->onPowerResume();
      }
      return TRUE;
    case WM_DEVICECHANGE:
      if (g_app) g_app->onDeviceChanged();
      return TRUE;
    case WM_TIMER:
      updateTitle();
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

std::filesystem::path exeDir() {
  wchar_t buf[MAX_PATH] = {0};
  GetModuleFileNameW(nullptr, buf, MAX_PATH);
  return std::filesystem::path(buf).parent_path();
}

bool fileExists(const std::filesystem::path& p) {
  std::error_code ec;
  return std::filesystem::exists(p, ec);
}

void writeText(const std::filesystem::path& path, const std::string& text) {
  FILE* f = _wfopen(path.wstring().c_str(), L"wb");
  if (!f) return;
  fputs(text.c_str(), f);
  fclose(f);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hinstance, HINSTANCE, PWSTR, int) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return 2;

  AppConfig config;
  const std::filesystem::path dir = exeDir();
  config.model_path = (dir / L"face_detection_yunet_2026may.onnx").wstring();
  config.noise_path = (dir / L"fx_digital_noise_01_d.gray").wstring();
  config.output_dir = (dir / L"out").wstring();
  const std::filesystem::path default_calib = dir / L"yunet_calibration.json";
  if (fileExists(default_calib)) config.calib_path = default_calib.string();
  const std::filesystem::path default_presets = dir / L"presets.json";
  if (fileExists(default_presets)) config.presets_path = default_presets.string();

  long long max_frames = 0;
  long long inject_capture_loss = 0;
  long long inject_device_lost = 0;
  std::wstring shot_path;
  std::wstring export_path;
  bool quit_after_export = false;
  bool start_record = false;
  bool open_panels = false;
  bool selftest = false;
  bool selftest_gpu = false;
  for (int i = 1; i < argc; ++i) {
    const std::wstring k = argv[i];
    auto next = [&](std::wstring& dst) {
      if (i + 1 >= argc) return false;
      dst = argv[++i];
      return true;
    };
    std::wstring v;
    bool ok = true;
    if (k == L"--model") {
      ok = next(v);
      config.model_path = v;
    } else if (k == L"--calib") {
      ok = next(v);
      config.calib_path = std::filesystem::path(v).string();
    } else if (k == L"--params") {
      ok = next(v);
      config.params_path = std::filesystem::path(v).string();
    } else if (k == L"--presets") {
      ok = next(v);
      config.presets_path = std::filesystem::path(v).string();
    } else if (k == L"--noise") {
      ok = next(v);
      config.noise_path = v;
    } else if (k == L"--file") {
      ok = next(v);
      config.file_path = v;
      config.device_index = -1;
    } else if (k == L"--device") {
      ok = next(v);
      config.device_index = _wtoi(v.c_str());
    } else if (k == L"--width") {
      ok = next(v);
      config.preferred_width = _wtoi(v.c_str());
    } else if (k == L"--height") {
      ok = next(v);
      config.preferred_height = _wtoi(v.c_str());
    } else if (k == L"--out") {
      ok = next(v);
      config.output_dir = v;
    } else if (k == L"--frames") {
      ok = next(v);
      max_frames = _wtoi64(v.c_str());
    } else if (k == L"--shot") {
      ok = next(v);
      shot_path = v;
    } else if (k == L"--record") {
      start_record = true;
    } else if (k == L"--open-panels") {
      open_panels = true;
    } else if (k == L"--selftest") {
      selftest = true;
    } else if (k == L"--gpu") {
      config.use_gpu = true;
    } else if (k == L"--selftest-gpu") {
      selftest_gpu = true;
      config.use_gpu = true;
    } else if (k == L"--inject-capture-loss") {
      ok = next(v);
      inject_capture_loss = _wtoi64(v.c_str());
    } else if (k == L"--inject-device-lost") {
      ok = next(v);
      inject_device_lost = _wtoi64(v.c_str());
    } else if (k == L"--export") {
      ok = next(v);
      export_path = v;
    } else if (k == L"--quit-after-export") {
      quit_after_export = true;
    } else {
      ok = false;
    }
    if (!ok) {
      MessageBoxW(nullptr, L"参数错误或缺少取值", L"camera_mask", MB_OK | MB_ICONERROR);
      LocalFree(argv);
      return 2;
    }
  }
  LocalFree(argv);

  WNDCLASSEXW wc = {};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WndProc;
  wc.hInstance = hinstance;
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.lpszClassName = L"CameraMaskWin";
  RegisterClassExW(&wc);

  HMENU menu = CreateMenu();
  HMENU file_menu = CreatePopupMenu();
  AppendMenuW(file_menu, MF_STRING, kMenuImportVideo, L"导入视频并导出打码视频…\tI");
  AppendMenuW(file_menu, MF_STRING, kMenuOpenCamera, L"打开摄像头（实时预览 / 录像）\tC");
  AppendMenuW(file_menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(file_menu, MF_STRING, kMenuQuit, L"退出\tQ");
  AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(file_menu), L"文件");
  HMENU view = CreatePopupMenu();
  AppendMenuW(view, MF_STRING, kMenuSimple, L"简单调节\tP");
  AppendMenuW(view, MF_STRING, kMenuExpert, L"专业参数\tE");
  AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"视图");

  RECT rc = {0, 0, 1280, 720};
  AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, TRUE);
  HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"camera_mask 面部遮蔽", WS_OVERLAPPEDWINDOW,
                              CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
                              rc.bottom - rc.top, nullptr, menu, hinstance, nullptr);
  if (!hwnd) return 2;
  g_hwnd = hwnd;
  ShowWindow(hwnd, SW_SHOW);
  UpdateWindow(hwnd);

  App app;
  g_app = &app;
  std::string err;
  if (!app.init(hwnd, config, &err)) {
    // 自动化模式（--frames / --selftest）不弹窗，改为写错误文件，避免阻塞。
    writeText(dir / L"camera_mask_win_error.txt", err);
    if (max_frames <= 0 && !selftest) {
      MessageBoxA(hwnd, err.c_str(), "初始化失败", MB_OK | MB_ICONERROR);
    }
    g_app = nullptr;
    return 1;
  }

  if (!config.presets_path.empty()) {
    std::string perr;
    app.loadPresets(config.presets_path, &perr);
  }

  ParamPanel panel(hinstance, &app);
  g_panel = &panel;

  // 模式①：命令行指定了导出目标时，在首帧之后自动开始导出。
  if (!export_path.empty()) {
    if (config.file_path.empty()) {
      writeText(dir / L"camera_mask_win_error.txt", "--export 需要与 --file 一起使用");
      g_app = nullptr;
      return 2;
    }
    app.requestExport(export_path);
  }

  SetTimer(hwnd, 1, 500, nullptr);
  updateTitle();

  bool record_started = false;
  bool panels_opened = false;
  bool selftest_done = false;
  bool gpu_parity_started = false;
  bool capture_loss_injected = false;
  bool device_lost_injected = false;
  int exit_code = 0;

  bool quit = false;
  MSG msg = {};
  while (!quit) {
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
        quit = true;
        break;
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    if (quit) break;
    if (!app.tick()) break;

    // 录像与面板都需要先有一帧画面。
    if (app.framesProcessed() > 0) {
      if (start_record && !record_started) {
        app.toggleRecord();
        record_started = true;
      }
      if (open_panels && !panels_opened) {
        panel.showSimple();
        panel.showExpert();
        panels_opened = true;
      }
      if (selftest && !selftest_done) {
        std::string report;
        const bool ok = panel.selfTest(&report);
        writeText(dir / L"panel_selftest.txt", report);
        exit_code = ok ? 0 : 1;
        selftest_done = true;
        app.requestQuit();
      }
      if (selftest_gpu && !gpu_parity_started) {
        const long long want = max_frames > 1 ? std::min<long long>(max_frames - 1, 30) : 30;
        app.setGpuParityDiffPath((dir / L"gpu_parity_diff.png").wstring());
        app.startGpuParity(static_cast<int>(want));
        gpu_parity_started = true;
      }
    }
    if (inject_capture_loss > 0 && !capture_loss_injected &&
        app.framesProcessed() >= inject_capture_loss) {
      app.injectCaptureLoss();
      capture_loss_injected = true;
    }
    if (inject_device_lost > 0 && !device_lost_injected &&
        app.framesProcessed() >= inject_device_lost) {
      app.injectGraphicsDeviceLost();
      device_lost_injected = true;
    }
    if (quit_after_export && app.exportFinished()) break;
    if (max_frames > 0 && app.framesProcessed() >= max_frames) break;
  }

  KillTimer(hwnd, 1);
  if (!export_path.empty() || app.exportFinished()) {
    char buf[256];
    snprintf(buf, sizeof(buf), "导出完成: %s\n导出帧数: %lld\n", app.exportFinished() ? "是" : "否",
             app.exportFrames());
    writeText(dir / L"export_report.txt", buf);
    if (!export_path.empty() && !app.exportFinished()) exit_code = 1;
  }
  if (inject_capture_loss > 0 || inject_device_lost > 0) {
    const std::string report = app.faultReport();
    bool ok = max_frames <= 0 || app.framesProcessed() >= max_frames;
    if (inject_capture_loss > 0 && app.reopenCount() < 1) ok = false;
    if (inject_device_lost > 0 && app.deviceRecreateCount() < 1) ok = false;
    writeText(dir / L"fault_injection.txt", report + (ok ? "判定: 通过\n" : "判定: 未通过\n"));
    exit_code = ok ? 0 : 1;
  }
  if (selftest_gpu) {
    const std::string report = app.gpuParityReport();
    const bool ok = app.gpuParityPassed();
    writeText(dir / L"gpu_parity.txt", report + (ok ? "判定: 通过\n" : "判定: 未通过\n"));
    exit_code = ok ? 0 : 1;
  }
  if (!shot_path.empty()) {
    std::string shot_err;
    if (!app.screenshotTo(shot_path, &shot_err)) {
      writeText(dir / L"camera_mask_win_error.txt", "截图失败: " + shot_err);
    }
  }
  g_panel = nullptr;
  app.shutdown();
  g_app = nullptr;
  return exit_code;
}
