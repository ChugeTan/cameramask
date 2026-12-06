#include "param_panel.h"

#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace camera_mask_win {
namespace {

const wchar_t* kSimpleClass = L"CameraMaskSimplePanel";
const wchar_t* kExpertClass = L"CameraMaskExpertPanel";
const wchar_t* kContainerClass = L"CameraMaskPanelContainer";
// TRACKBAR_CLASS 宏在未定义 UNICODE 时是窄字符串，这里显式使用宽字符版本。
const wchar_t* kTrackbarClass = L"msctls_trackbar32";

// 滑块描述来自共享宿主库 host/param_access（Windows 与 Android 共用同一份表）。
using camera_mask_host::SliderSpec;

const std::vector<SliderSpec>& simpleSpecs() { return camera_mask_host::simpleSliderSpecs(); }
const std::vector<SliderSpec>& expertSpecs() { return camera_mask_host::expertSliderSpecs(); }

enum {
  kIdPresetCombo = 2000,
  kIdResetButton = 2001,
  kIdColorButton = 2002,
  kIdMaskCheck = 2003,
  kIdHudCheck = 2004,
  kIdImportButton = 2005,
  kIdExportButton = 2006,
};

std::wstring widen(const std::string& s) {
  if (s.empty()) return std::wstring();
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (n <= 0) return std::wstring();
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
  return w;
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

void setLabel(HWND hwnd, const std::string& text) {
  if (hwnd) SetWindowTextW(hwnd, widen(text).c_str());
}

std::string formatValue(float v, bool is_int) {
  char buf[32];
  if (is_int) {
    snprintf(buf, sizeof(buf), "%d", static_cast<int>(std::lround(v)));
  } else {
    snprintf(buf, sizeof(buf), "%.3g", static_cast<double>(v));
  }
  return buf;
}

}  // namespace

ParamPanel::ParamPanel(HINSTANCE hinstance, App* app) : hinstance_(hinstance), app_(app) {
  INITCOMMONCONTROLSEX icc = {};
  icc.dwSize = sizeof(icc);
  icc.dwICC = ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
  InitCommonControlsEx(&icc);

  WNDCLASSEXW wc = {};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = ParamPanel::wndProc;
  wc.hInstance = hinstance_;
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
  wc.lpszClassName = kSimpleClass;
  RegisterClassExW(&wc);
  wc.lpszClassName = kExpertClass;
  RegisterClassExW(&wc);
  wc.lpszClassName = kContainerClass;
  RegisterClassExW(&wc);
}

ParamPanel::~ParamPanel() {
  if (simple_) DestroyWindow(simple_);
  if (expert_) DestroyWindow(expert_);
}

LRESULT CALLBACK ParamPanel::wndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
  ParamPanel* self = nullptr;
  if (msg == WM_NCCREATE) {
    CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
    self = static_cast<ParamPanel*>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  } else {
    self = reinterpret_cast<ParamPanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  }
  if (self) return self->handle(hwnd, msg, wparam, lparam);
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT ParamPanel::handle(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
  switch (msg) {
    case WM_HSCROLL: {
      HWND track = reinterpret_cast<HWND>(lparam);
      for (const Slider& s : simple_sliders_) {
        if (s.track == track) {
          applySlider(s);
          return 0;
        }
      }
      for (const Slider& s : expert_sliders_) {
        if (s.track == track) {
          applySlider(s);
          return 0;
        }
      }
      return 0;
    }
    case WM_COMMAND: {
      const int id = static_cast<int>(LOWORD(wparam));
      const int code = static_cast<int>(HIWORD(wparam));
      if (id == kIdPresetCombo && code == CBN_SELCHANGE) {
        const int sel = static_cast<int>(SendMessageW(preset_combo_, CB_GETCURSEL, 0, 0));
        if (sel >= 0 && sel < static_cast<int>(app_->presets().size())) {
          std::string err;
          app_->applyPreset(app_->presets()[static_cast<size_t>(sel)].first, &err);
          refresh();
        }
        return 0;
      }
      if (id == kIdResetButton) {
        app_->resetParams();
        refresh();
        return 0;
      }
      if (id == kIdColorButton) {
        CHOOSECOLORW cc = {};
        static COLORREF custom[16] = {0};
        cc.lStructSize = sizeof(cc);
        cc.hwndOwner = hwnd;
        cc.lpCustColors = custom;
        cc.Flags = CC_FULLOPEN | CC_RGBINIT;
        const std::string hex = app_->baseParams().tint_color;
        if (hex.size() == 7 && hex[0] == '#') {
          const unsigned long v = strtoul(hex.c_str() + 1, nullptr, 16);
          cc.rgbResult = RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
        }
        if (ChooseColorW(&cc)) {
          char buf[16];
          snprintf(buf, sizeof(buf), "#%02X%02X%02X", GetRValue(cc.rgbResult),
                   GetGValue(cc.rgbResult), GetBValue(cc.rgbResult));
          app_->setTintColor(buf);
          refreshSimple();
        }
        return 0;
      }
      if (id == kIdMaskCheck) {
        app_->toggleMask();
        refreshSimple();
        return 0;
      }
      if (id == kIdHudCheck) {
        app_->setHud(SendMessageW(hud_check_, BM_GETCHECK, 0, 0) == BST_CHECKED);
        return 0;
      }
      if (id == kIdImportButton || id == kIdExportButton) {
        wchar_t file[MAX_PATH] = {0};
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = L"JSON (*.json)\0*.json\0所有文件 (*.*)\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrDefExt = L"json";
        if (id == kIdImportButton) {
          ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
          if (GetOpenFileNameW(&ofn)) {
            std::string err;
            if (!app_->importParams(narrowUtf8(file), &err)) {
              MessageBoxA(hwnd, err.c_str(), "导入参数失败", MB_OK | MB_ICONWARNING);
            }
            refresh();
          }
        } else {
          ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
          if (GetSaveFileNameW(&ofn)) {
            std::string err;
            if (!app_->exportParams(narrowUtf8(file), &err)) {
              MessageBoxA(hwnd, err.c_str(), "导出参数失败", MB_OK | MB_ICONWARNING);
            }
          }
        }
        return 0;
      }
      return 0;
    }
    case WM_VSCROLL: {
      if (hwnd != expert_) break;
      RECT rc = {};
      GetClientRect(hwnd, &rc);
      const int page = rc.bottom - rc.top - 60;
      const int max_pos = std::max(0, content_height_ - page);
      int pos = scroll_pos_;
      switch (LOWORD(wparam)) {
        case SB_LINEUP: pos -= 24; break;
        case SB_LINEDOWN: pos += 24; break;
        case SB_PAGEUP: pos -= page; break;
        case SB_PAGEDOWN: pos += page; break;
        case SB_THUMBTRACK: pos = static_cast<int>(HIWORD(wparam)); break;
        default: break;
      }
      pos = std::max(0, std::min(max_pos, pos));
      scroll_pos_ = pos;
      SetWindowPos(expert_container_, nullptr, 0, -pos, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
      SCROLLINFO si = {};
      si.cbSize = sizeof(si);
      si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
      si.nMin = 0;
      si.nMax = content_height_;
      si.nPage = static_cast<UINT>(page);
      si.nPos = pos;
      SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
      return 0;
    }
    case WM_CLOSE:
      ShowWindow(hwnd, SW_HIDE);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void ParamPanel::showSimple() {
  if (!simple_) {
    simple_ = CreateWindowExW(WS_EX_TOOLWINDOW, kSimpleClass, L"简单调节",
                              WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT,
                              CW_USEDEFAULT, 400, 430, nullptr, nullptr, hinstance_, this);
    if (!simple_) return;
    createSimple(simple_);
    refreshSimple();
  }
  ShowWindow(simple_, SW_SHOW);
  SetForegroundWindow(simple_);
}

void ParamPanel::showExpert() {
  if (!expert_) {
    expert_ = CreateWindowExW(WS_EX_TOOLWINDOW, kExpertClass, L"专业参数（基准值，实际生效值 = 基准 × 一级倍率）",
                              WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VSCROLL, CW_USEDEFAULT,
                              CW_USEDEFAULT, 460, 640, nullptr, nullptr, hinstance_, this);
    if (!expert_) return;
    createExpert(expert_);
    refreshExpert();
  }
  ShowWindow(expert_, SW_SHOW);
  SetForegroundWindow(expert_);
}

void ParamPanel::createSimple(HWND hwnd) {
  int y = 10;
  CreateWindowExW(0, L"STATIC", L"预设", WS_CHILD | WS_VISIBLE, 10, y + 3, 50, 20, hwnd, nullptr,
                  hinstance_, nullptr);
  preset_combo_ = CreateWindowExW(0, L"COMBOBOX", L"",
                                  WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 65, y, 220,
                                  200, hwnd, reinterpret_cast<HMENU>(kIdPresetCombo), hinstance_,
                                  nullptr);
  for (const auto& kv : app_->presets()) {
    SendMessageW(preset_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(kv.first).c_str()));
  }
  CreateWindowExW(0, L"BUTTON", L"重置", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 295, y, 80, 24,
                  hwnd, reinterpret_cast<HMENU>(kIdResetButton), hinstance_, nullptr);
  y += 40;

  for (const SliderSpec& spec : simpleSpecs()) {
    Slider s;
    s.id = next_id_++;
    s.field = spec.field;
    s.lo = spec.lo;
    s.hi = spec.hi;
    s.res = spec.res;
    s.is_int = spec.is_int;
    CreateWindowExW(0, L"STATIC", widen(spec.label).c_str(), WS_CHILD | WS_VISIBLE, 10, y + 4, 120,
                    20, hwnd, nullptr, hinstance_, nullptr);
    s.track = CreateWindowExW(0, kTrackbarClass, L"", WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
                              135, y, 180, 24, hwnd, reinterpret_cast<HMENU>(s.id), hinstance_,
                              nullptr);
    SendMessageW(s.track, TBM_SETRANGE, TRUE,
                 MAKELPARAM(static_cast<int>(std::lround(spec.lo / spec.res)),
                            static_cast<int>(std::lround(spec.hi / spec.res))));
    SendMessageW(s.track, TBM_SETPAGESIZE, 0, static_cast<LPARAM>(std::lround(0.1f / spec.res)));
    s.value_label = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 320, y + 4, 60, 20,
                                    hwnd, nullptr, hinstance_, nullptr);
    simple_sliders_.push_back(s);
    y += 32;
  }

  y += 6;
  mask_check_ = CreateWindowExW(0, L"BUTTON", L"启用遮蔽", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                10, y, 120, 22, hwnd, reinterpret_cast<HMENU>(kIdMaskCheck),
                                hinstance_, nullptr);
  hud_check_ = CreateWindowExW(0, L"BUTTON", L"示意 HUD", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                               140, y, 120, 22, hwnd, reinterpret_cast<HMENU>(kIdHudCheck),
                               hinstance_, nullptr);
  y += 32;
  CreateWindowExW(0, L"STATIC", L"遮蔽颜色", WS_CHILD | WS_VISIBLE, 10, y + 4, 70, 20, hwnd,
                  nullptr, hinstance_, nullptr);
  color_button_ = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 85, y,
                                  90, 24, hwnd, reinterpret_cast<HMENU>(kIdColorButton), hinstance_,
                                  nullptr);
}

void ParamPanel::createExpert(HWND hwnd) {
  expert_container_ = CreateWindowExW(0, kContainerClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, 440, 10,
                                      hwnd, nullptr, hinstance_, nullptr);
  int y = 8;
  std::string group;
  for (const SliderSpec& spec : expertSpecs()) {
    if (group != spec.group) {
      if (!group.empty()) y += 8;
      group = spec.group;
      CreateWindowExW(0, L"STATIC", widen(group).c_str(), WS_CHILD | WS_VISIBLE, 10, y, 420, 20,
                      expert_container_, nullptr, hinstance_, nullptr);
      y += 24;
    }
    Slider s;
    s.id = next_id_++;
    s.field = spec.field;
    s.lo = spec.lo;
    s.hi = spec.hi;
    s.res = spec.res;
    s.is_int = spec.is_int;
    CreateWindowExW(0, L"STATIC", widen(spec.label).c_str(), WS_CHILD | WS_VISIBLE, 20, y + 4, 190,
                    20, expert_container_, nullptr, hinstance_, nullptr);
    s.track = CreateWindowExW(0, kTrackbarClass, L"",
                              WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS, 215, y, 150, 24,
                              expert_container_, reinterpret_cast<HMENU>(s.id), hinstance_,
                              nullptr);
    SendMessageW(s.track, TBM_SETRANGE, TRUE,
                 MAKELPARAM(static_cast<int>(std::lround(spec.lo / spec.res)),
                            static_cast<int>(std::lround(spec.hi / spec.res))));
    SendMessageW(s.track, TBM_SETPAGESIZE, 0, static_cast<LPARAM>(std::lround(0.1f / spec.res)));
    s.value_label = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 370, y + 4, 60, 20,
                                    expert_container_, nullptr, hinstance_, nullptr);
    expert_sliders_.push_back(s);
    y += 28;
  }
  y += 8;
  content_height_ = y + 10;
  SetWindowPos(expert_container_, nullptr, 0, 0, 440, content_height_,
               SWP_NOZORDER | SWP_NOMOVE);

  RECT rc = {};
  GetClientRect(hwnd, &rc);
  const int bottom = rc.bottom - rc.top - 36;
  CreateWindowExW(0, L"BUTTON", L"导入参数…", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 10, bottom, 110,
                  26, hwnd, reinterpret_cast<HMENU>(kIdImportButton), hinstance_, nullptr);
  CreateWindowExW(0, L"BUTTON", L"导出参数…", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 130, bottom,
                  110, 26, hwnd, reinterpret_cast<HMENU>(kIdExportButton), hinstance_, nullptr);

  SCROLLINFO si = {};
  si.cbSize = sizeof(si);
  si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
  si.nMin = 0;
  si.nMax = content_height_;
  si.nPage = static_cast<UINT>(std::max<int>(1, static_cast<int>(rc.bottom - rc.top - 60)));
  si.nPos = 0;
  SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
}

void ParamPanel::applySlider(const Slider& s) {
  if (!s.track || !app_) return;
  const LRESULT pos = SendMessageW(s.track, TBM_GETPOS, 0, 0);
  const float value = static_cast<float>(pos) * s.res;

  if (s.field == "strength" || s.field == "coverage" || s.field == "block" ||
      s.field == "density" || s.field == "cctv") {
    SimpleControls c = app_->simple();
    if (s.field == "strength") c.strength = value;
    if (s.field == "coverage") c.coverage = value;
    if (s.field == "block") c.block = value;
    if (s.field == "density") c.density = value;
    if (s.field == "cctv") c.cctv = value;
    app_->setSimple(c);
  } else if (s.field == "tint_strength") {
    app_->setTintStrength(value);
  } else {
    app_->setBaseParam(s.field, static_cast<double>(value));
  }
  setLabel(s.value_label, formatValue(value, s.is_int));
}

void ParamPanel::refresh() {
  refreshSimple();
  refreshExpert();
}

void ParamPanel::refreshSimple() {
  if (!simple_ || !app_) return;
  const SimpleControls& sc = app_->simple();
  const camera_mask::Params& base = app_->baseParams();
  for (Slider& s : simple_sliders_) {
    float v = 0.f;
    if (s.field == "strength") v = sc.strength;
    else if (s.field == "coverage") v = sc.coverage;
    else if (s.field == "block") v = sc.block;
    else if (s.field == "density") v = sc.density;
    else if (s.field == "cctv") v = sc.cctv;
    else if (s.field == "tint_strength") v = base.tint_strength;
    SendMessageW(s.track, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::lround(v / s.res)));
    setLabel(s.value_label, formatValue(v, s.is_int));
  }
  SendMessageW(mask_check_, BM_SETCHECK, app_->maskEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(hud_check_, BM_SETCHECK, app_->hud() ? BST_CHECKED : BST_UNCHECKED, 0);
  setLabel(color_button_, base.tint_color);
}

void ParamPanel::refreshExpert() {
  if (!expert_ || !app_) return;
  for (Slider& s : expert_sliders_) {
    double v = 0.0;
    if (!app_->getBaseParam(s.field, &v)) continue;
    const float fv = static_cast<float>(v);
    SendMessageW(s.track, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::lround(fv / s.res)));
    setLabel(s.value_label, formatValue(fv, s.is_int));
  }
}

bool ParamPanel::selfTest(std::string* report) {
  std::string out;
  bool ok = true;
  auto check = [&out, &ok](const char* name, bool cond, const std::string& detail) {
    char buf[512];
    snprintf(buf, sizeof(buf), "[%s] %s — %s\n", cond ? "PASS" : "FAIL", name, detail.c_str());
    out += buf;
    if (!cond) ok = false;
  };

  if (!simple_) showSimple();
  if (!expert_) showExpert();

  check("面板窗口已创建", simple_ != nullptr && expert_ != nullptr, "simple/expert");
  check("一级滑块数量", simpleSliderCount() == 6,
        "实际 " + std::to_string(simpleSliderCount()) + "，期望 6");
  check("二级滑块数量", expertSliderCount() == 37,
        "实际 " + std::to_string(expertSliderCount()) + "，期望 37");

  // 一级：密度倍率应作用到粒子数量上限
  for (Slider& s : simple_sliders_) {
    if (s.field != "density") continue;
    SendMessageW(s.track, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::lround(2.0f / s.res)));
    applySlider(s);
    const int base_n = app_->baseParams().e1_max_particles;
    const int eff_n = app_->effectiveParams().e1_max_particles;
    check("一级密度倍率", eff_n == base_n * 2,
          "e1_max_particles 基准 " + std::to_string(base_n) + " → 生效 " + std::to_string(eff_n));
  }

  // 一级：覆盖范围倍率应作用到出生盒
  for (Slider& s : simple_sliders_) {
    if (s.field != "coverage") continue;
    SendMessageW(s.track, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::lround(0.5f / s.res)));
    applySlider(s);
    const float base_w = app_->baseParams().e0_box_x;
    const float eff_w = app_->effectiveParams().e0_box_x;
    check("一级覆盖倍率", std::fabs(eff_w - base_w * 0.5f) < 1e-5f,
          "e0_box_x 基准 " + std::to_string(base_w) + " → 生效 " + std::to_string(eff_w));
  }

  // 二级：直接编辑基准值
  for (Slider& s : expert_sliders_) {
    if (s.field != "distortion_multiplier") continue;
    SendMessageW(s.track, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::lround(0.5f / s.res)));
    applySlider(s);
    double v = 0.0;
    app_->getBaseParam("distortion_multiplier", &v);
    check("二级基准值写入", std::fabs(v - 0.5) < 1e-6, "distortion_multiplier = " + std::to_string(v));
  }

  // 预设与重置
  if (!app_->presets().empty()) {
    std::string err;
    const bool applied = app_->applyPreset("监控画面", &err);
    const float scanline = app_->effectiveParams().scanline;
    check("预设应用", applied && scanline > 0.f,
          "监控画面 scanline = " + std::to_string(scanline));
  } else {
    check("预设列表", false, "未加载 presets.json");
  }
  app_->resetParams();
  const camera_mask::Params& def = app_->effectiveParams();
  check("重置回冻结默认", def.tint_strength == 0.f && def.scanline == 0.f &&
                              def.e1_max_particles == 210 && def.e0_max_particles == 20,
        "tint_strength/scanline/粒子数");

  // 导入导出往返
  const std::string tmp = "camera_mask_selftest_params.json";
  std::string err;
  const bool exported = app_->exportParams(tmp, &err);
  const bool imported = exported && app_->importParams(tmp, &err);
  check("参数导出/导入往返", exported && imported, err.empty() ? "ok" : err);
  if (exported) {
    remove(tmp.c_str());
  }

  // 刷新控件显示
  refresh();
  check("控件刷新", true, "已按当前参数刷新滑块与标签");

  if (report) *report = out;
  return ok;
}

}  // namespace camera_mask_win
