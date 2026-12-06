// YuNet 检测探针：验证 ONNX Runtime 接入与解码，并导出标定所需的原始输出。
//
// 用法：
//   yunet_probe --model <onnx> [--calib <json>]
//               (--image <file> | --images <dir>)
//               [--out <jsonl>] [--annotate <dir>] [--score <f>] [--nms <f>]
//
// 输出 JSONL 每行一张图：
//   {"file":..., "width":..., "height":..., "raw":[{x,y,w,h,kps[10],score}],
//    "faces":[{cx,cy,width_px,height_px,yaw,pitch,roll,score}]}

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "face_detector.h"
#include "onnx_yunet_detector.h"
#include "wic_image.h"

using namespace camera_mask_host;
using namespace camera_mask_win;

namespace {

void setPixel(Image& img, int x, int y, uint8_t b, uint8_t g, uint8_t r) {
  if (x < 0 || y < 0 || x >= img.width || y >= img.height) return;
  uint8_t* p = &img.bgr[(static_cast<size_t>(y) * static_cast<size_t>(img.width) +
                         static_cast<size_t>(x)) * 3u];
  p[0] = b;
  p[1] = g;
  p[2] = r;
}

void drawRect(Image& img, int x0, int y0, int x1, int y1, uint8_t b, uint8_t g, uint8_t r) {
  for (int x = x0; x <= x1; ++x) {
    setPixel(img, x, y0, b, g, r);
    setPixel(img, x, y1, b, g, r);
  }
  for (int y = y0; y <= y1; ++y) {
    setPixel(img, x0, y, b, g, r);
    setPixel(img, x1, y, b, g, r);
  }
}

void drawCross(Image& img, float cx, float cy, int half, uint8_t b, uint8_t g, uint8_t r) {
  const int ix = static_cast<int>(std::lround(cx));
  const int iy = static_cast<int>(std::lround(cy));
  for (int d = -half; d <= half; ++d) {
    setPixel(img, ix + d, iy, b, g, r);
    setPixel(img, ix, iy + d, b, g, r);
  }
}

std::string jsonEscape(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '"' || c == '\\') {
      out.push_back('\\');
      out.push_back(c);
    } else if (c == '\n') {
      out += "\\n";
    } else {
      out.push_back(c);
    }
  }
  return out;
}

bool isImageFile(const std::filesystem::path& p) {
  std::string ext = p.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp";
}

}  // namespace

int main(int argc, char** argv) {
  std::string model;
  std::string calib;
  std::string image;
  std::string images_dir;
  std::string out_path;
  std::string annotate_dir;
  YunetOptions options;

  for (int i = 1; i < argc; ++i) {
    const std::string k = argv[i];
    auto next = [&](std::string& dst) {
      if (i + 1 >= argc) return false;
      dst = argv[++i];
      return true;
    };
    bool ok = true;
    if (k == "--model") ok = next(model);
    else if (k == "--calib") ok = next(calib);
    else if (k == "--image") ok = next(image);
    else if (k == "--images") ok = next(images_dir);
    else if (k == "--out") ok = next(out_path);
    else if (k == "--annotate") ok = next(annotate_dir);
    else if (k == "--score") {
      std::string v;
      ok = next(v);
      options.score_threshold = static_cast<float>(std::atof(v.c_str()));
    } else if (k == "--nms") {
      std::string v;
      ok = next(v);
      options.nms_threshold = static_cast<float>(std::atof(v.c_str()));
    } else {
      std::fprintf(stderr, "未知参数: %s\n", k.c_str());
      return 2;
    }
    if (!ok) {
      std::fprintf(stderr, "参数缺少取值: %s\n", k.c_str());
      return 2;
    }
  }
  if (model.empty() || (image.empty() && images_dir.empty())) {
    std::fprintf(stderr, "用法: yunet_probe --model <onnx> [--calib <json>] "
                         "(--image <file> | --images <dir>) [--out <jsonl>] "
                         "[--annotate <dir>] [--score <f>] [--nms <f>]\n");
    return 2;
  }

  DetectorCalibration calibration;
  if (!calib.empty()) {
    std::string err;
    if (!calibration.loadFromJson(calib, &err)) {
      std::fprintf(stderr, "读取标定文件失败: %s\n", err.c_str());
      return 2;
    }
  }

  YunetDetector detector(std::filesystem::path(model).wstring(), calibration, options);
  if (!detector.valid()) {
    std::fprintf(stderr, "检测器初始化失败: %s\n", detector.lastError().c_str());
    return 2;
  }
  std::printf("检测器: %s\n", detector.name());

  std::vector<std::filesystem::path> files;
  if (!image.empty()) {
    files.push_back(std::filesystem::path(image));
  } else {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(images_dir, ec)) {
      if (entry.is_regular_file() && isImageFile(entry.path())) files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
  }
  if (files.empty()) {
    std::fprintf(stderr, "没有可处理的图像\n");
    return 2;
  }

  std::ofstream out;
  if (!out_path.empty()) out.open(out_path, std::ios::binary | std::ios::trunc);

  int total_faces = 0;
  for (const std::filesystem::path& f : files) {
    Image img;
    std::string err;
    if (!loadImageBgr(f.wstring(), img, &err)) {
      std::fprintf(stderr, "%s: %s\n", f.string().c_str(), err.c_str());
      continue;
    }
    std::vector<camera_mask::FaceDetection> faces;
    if (!detector.detect(img.bgr.data(), img.width, img.height, img.stride(), faces)) {
      std::fprintf(stderr, "%s: 检测失败: %s\n", f.string().c_str(), detector.lastError().c_str());
      continue;
    }
    const std::vector<YunetDetector::RawFace>& raw = detector.lastRaw();
    total_faces += static_cast<int>(faces.size());
    std::printf("%s %dx%d -> %zu 张人脸\n", f.filename().string().c_str(), img.width, img.height,
                faces.size());
    for (size_t i = 0; i < faces.size(); ++i) {
      const camera_mask::FaceDetection& d = faces[i];
      std::printf("  #%zu score=%.3f cx=%.1f cy=%.1f w=%.1f h=%.1f yaw=%.3f pitch=%.3f roll=%.3f\n",
                  i, static_cast<double>(d.score), static_cast<double>(d.cx),
                  static_cast<double>(d.cy), static_cast<double>(d.width_px),
                  static_cast<double>(d.height_px), static_cast<double>(d.yaw),
                  static_cast<double>(d.pitch), static_cast<double>(d.roll));
    }

    if (out.is_open()) {
      out << "{\"file\":\"" << jsonEscape(f.string()) << "\",\"width\":" << img.width
          << ",\"height\":" << img.height << ",\"raw\":[";
      for (size_t i = 0; i < raw.size(); ++i) {
        if (i) out << ",";
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "{\"x\":%.6g,\"y\":%.6g,\"w\":%.6g,\"h\":%.6g,\"kps\":[", 
                      static_cast<double>(raw[i].x), static_cast<double>(raw[i].y),
                      static_cast<double>(raw[i].w), static_cast<double>(raw[i].h));
        out << buf;
        for (int k = 0; k < 10; ++k) {
          if (k) out << ",";
          std::snprintf(buf, sizeof(buf), "%.6g", static_cast<double>(raw[i].kps[k]));
          out << buf;
        }
        std::snprintf(buf, sizeof(buf), "],\"score\":%.6g}", static_cast<double>(raw[i].score));
        out << buf;
      }
      out << "],\"faces\":[";
      for (size_t i = 0; i < faces.size(); ++i) {
        if (i) out << ",";
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "{\"cx\":%.6g,\"cy\":%.6g,\"width_px\":%.6g,\"height_px\":%.6g,"
                      "\"yaw\":%.6g,\"pitch\":%.6g,\"roll\":%.6g,\"score\":%.6g}",
                      static_cast<double>(faces[i].cx), static_cast<double>(faces[i].cy),
                      static_cast<double>(faces[i].width_px),
                      static_cast<double>(faces[i].height_px), static_cast<double>(faces[i].yaw),
                      static_cast<double>(faces[i].pitch), static_cast<double>(faces[i].roll),
                      static_cast<double>(faces[i].score));
        out << buf;
      }
      out << "]}\n";
    }

    if (!annotate_dir.empty()) {
      Image annotated = img;
      for (size_t i = 0; i < raw.size(); ++i) {
        const YunetDetector::RawFace& r = raw[i];
        drawRect(annotated, static_cast<int>(r.x), static_cast<int>(r.y),
                 static_cast<int>(r.x + r.w), static_cast<int>(r.y + r.h), 0, 255, 0);
        for (int n = 0; n < 5; ++n) {
          drawCross(annotated, r.kps[2 * n], r.kps[2 * n + 1], 3, 0, 0, 255);
        }
      }
      for (const camera_mask::FaceDetection& d : faces) {
        drawCross(annotated, d.cx, d.cy, 5, 255, 0, 0);
      }
      std::error_code ec;
      std::filesystem::create_directories(annotate_dir, ec);
      const std::filesystem::path dst =
          std::filesystem::path(annotate_dir) / (f.stem().string() + "_det.png");
      if (!saveImageBgr(dst.wstring(), annotated, &err)) {
        std::fprintf(stderr, "写标注图失败: %s\n", err.c_str());
      }
    }
  }

  std::printf("共 %zu 张图像，%d 张人脸\n", files.size(), total_faces);
  return 0;
}
