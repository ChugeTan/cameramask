// 噪声纹理读取（.gray：uint32 宽、uint32 高、灰度数据）。
//
// 不在宿主内做 PNG->灰度转换：OpenCV 的 IMREAD_GRAYSCALE 与常规 BT.601/BT.709 转换都不一致，
// 预固化原始灰度可保证与冻结观感逐像素一致。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "camera_mask/noise.h"

namespace camera_mask_host {

bool loadNoiseFromGrayBytes(const uint8_t* data, size_t size, camera_mask::NoiseTexture& out,
                            std::string* error = nullptr);
bool loadNoiseFromGrayFile(const std::string& path, camera_mask::NoiseTexture& out,
                           std::string* error = nullptr);

}  // namespace camera_mask_host
