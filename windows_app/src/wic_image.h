// 图像读写（WIC）。仅用于工具与离线校验，不进入实时流水线。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace camera_mask_win {

struct Image {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> bgr;  // BGR8，行跨度 = width * 3
  int stride() const { return width * 3; }
};

bool loadImageBgr(const std::wstring& path, Image& out, std::string* error = nullptr);
bool saveImageBgr(const std::wstring& path, const Image& img, std::string* error = nullptr);

}  // namespace camera_mask_win
