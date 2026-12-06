#include "noise_io.h"

#include <vector>

#include "camera_mask/file_io.h"

namespace camera_mask_host {

bool loadNoiseFromGrayBytes(const uint8_t* data, size_t size, camera_mask::NoiseTexture& out,
                            std::string* error) {
  if (!data || size < 8u) {
    if (error) *error = "噪声纹理文件过短";
    return false;
  }
  const uint32_t w = static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) |
                     (static_cast<uint32_t>(data[2]) << 16) |
                     (static_cast<uint32_t>(data[3]) << 24);
  const uint32_t h = static_cast<uint32_t>(data[4]) | (static_cast<uint32_t>(data[5]) << 8) |
                     (static_cast<uint32_t>(data[6]) << 16) |
                     (static_cast<uint32_t>(data[7]) << 24);
  const size_t need = static_cast<size_t>(w) * static_cast<size_t>(h);
  if (w == 0 || h == 0 || size < 8u + need) {
    if (error) *error = "噪声纹理尺寸不符";
    return false;
  }
  out = camera_mask::NoiseTexture::fromGray8(data + 8, static_cast<int>(w), static_cast<int>(h),
                                            static_cast<int>(w));
  if (!out.valid() && error) *error = "噪声纹理无效";
  return out.valid();
}

bool loadNoiseFromGrayFile(const std::string& path, camera_mask::NoiseTexture& out,
                           std::string* error) {
  std::vector<uint8_t> data;
  if (!camera_mask::readBinaryFile(path, data, error)) return false;
  return loadNoiseFromGrayBytes(data.data(), data.size(), out, error);
}

}  // namespace camera_mask_host
