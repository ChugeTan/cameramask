// 参数面板：一级“简单调节” + 二级“专业参数”（Win32，非模态）。
// 与 windows_viewer 的两级结构一致：
//   一级：预设、整体强度、覆盖范围、块大小、密度、遮蔽颜色与不透明度、监控感、开关
//   二级：37 个底层参数（编辑基准值，实际生效值 = 基准 × 一级倍率）
#pragma once

#include <string>
#include <vector>

#include <windows.h>

#include "app.h"

namespace camera_mask_win {

class ParamPanel {
 public:
  ParamPanel(HINSTANCE hinstance, App* app);
  ~ParamPanel();

  void showSimple();
  void showExpert();
  bool simpleCreated() const { return simple_ != nullptr; }
  bool expertCreated() const { return expert_ != nullptr; }
  int simpleSliderCount() const { return static_cast<int>(simple_sliders_.size()); }
  int expertSliderCount() const { return static_cast<int>(expert_sliders_.size()); }

  // 刷新控件位置（预设/重置/导入之后调用）。
  void refresh();

  // 自检：把一级滑块设到指定位置并读回 App 状态，用于自动化验证。
  bool selfTest(std::string* report);

 private:
  struct Slider {
    int id = 0;
    HWND track = nullptr;
    HWND value_label = nullptr;
    std::string field;   // 一级：strength/coverage/block/density/tint_strength/cctv；二级：参数名
    float lo = 0.f;
    float hi = 1.f;
    float res = 0.01f;
    bool is_int = false;
  };

  static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
  LRESULT handle(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

  void createSimple(HWND hwnd);
  void createExpert(HWND hwnd);
  void applySlider(const Slider& s);
  void refreshSimple();
  void refreshExpert();

  HINSTANCE hinstance_ = nullptr;
  App* app_ = nullptr;
  HWND simple_ = nullptr;
  HWND expert_ = nullptr;
  HWND expert_container_ = nullptr;
  HWND preset_combo_ = nullptr;
  HWND color_button_ = nullptr;
  HWND mask_check_ = nullptr;
  HWND hud_check_ = nullptr;
  std::vector<Slider> simple_sliders_;
  std::vector<Slider> expert_sliders_;
  int content_height_ = 0;
  int scroll_pos_ = 0;
  int next_id_ = 1000;
};

}  // namespace camera_mask_win
