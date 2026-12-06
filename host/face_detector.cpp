#include "face_detector.h"

#include <string>

#include "camera_mask/file_io.h"
#include "camera_mask/json.h"

namespace camera_mask_host {

bool DetectorCalibration::loadFromJson(const std::string& path, std::string* error) {
  std::string text;
  if (!camera_mask::readTextFile(path, text, error)) return false;
  return loadFromJsonText(text, error);
}

bool DetectorCalibration::loadFromJsonText(const std::string& text, std::string* error) {
  camera_mask::JsonValue root;
  if (!camera_mask::parseJson(text, root, error)) return false;
  if (!root.isObject()) {
    if (error) *error = "标定文件顶层必须是对象";
    return false;
  }
  auto rd = [&root](const char* key, float& v) {
    if (const camera_mask::JsonValue* n = root.find(key)) {
      if (n->isNumber()) v = static_cast<float>(n->number);
    }
  };
  rd("width_from_bbox", width_from_bbox);
  rd("width_from_iod", width_from_iod);
  rd("center_x_offset", center_x_offset);
  rd("center_y_offset", center_y_offset);
  rd("height_from_bbox", height_from_bbox);
  rd("yaw_sign", yaw_sign);
  rd("yaw_gain", yaw_gain);
  rd("pitch_sign", pitch_sign);
  rd("pitch_gain", pitch_gain);
  rd("roll_sign", roll_sign);
  rd("roll_gain", roll_gain);
  rd("pitch_ratio_neutral", pitch_ratio_neutral);
  rd("yaw_iod_scale", yaw_iod_scale);
  return true;
}

}  // namespace camera_mask_host
