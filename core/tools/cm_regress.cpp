// 离线视频回归工具：读取原始 BGR 帧 + 面部状态/检测（JSONL），
// 用共享核心渲染并输出原始帧与逐帧统计，供与 windows_viewer 参考实现对比。
//
// 用法：
//   cm_regress --frames in.raw --width W --height H
//              --noise noise.gray --noise-w NW --noise-h NH
//              --params params.json
//              (--faces faces.jsonl | --detections detections.jsonl)
//              --out-frames out.raw --out-stats stats.jsonl
//              [--out-faces faces_cpp.jsonl] [--out-params params_cpp.json]
//              [--seed N] [--max-frames N]

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "camera_mask/effect.h"
#include "camera_mask/file_io.h"
#include "camera_mask/json.h"
#include "camera_mask/postfx.h"

using namespace camera_mask;

namespace {

struct Args {
  std::string frames;
  std::string noise;
  std::string params;
  std::string faces;
  std::string detections;
  std::string out_frames;
  std::string out_stats;
  std::string out_faces;
  std::string out_params;
  int width = 0;
  int height = 0;
  int noise_w = 0;
  int noise_h = 0;
  int max_frames = -1;
  uint64_t seed = 20261205ULL;
  bool postfx = false;
};

bool parseArgs(int argc, char** argv, Args& a, std::string& err) {
  for (int i = 1; i < argc; ++i) {
    const std::string k = argv[i];
    auto next = [&](std::string& dst) {
      if (i + 1 >= argc) return false;
      dst = argv[++i];
      return true;
    };
    auto nextInt = [&](int& dst) {
      if (i + 1 >= argc) return false;
      dst = std::atoi(argv[++i]);
      return true;
    };
    bool ok = true;
    if (k == "--frames") ok = next(a.frames);
    else if (k == "--noise") ok = next(a.noise);
    else if (k == "--params") ok = next(a.params);
    else if (k == "--faces") ok = next(a.faces);
    else if (k == "--detections") ok = next(a.detections);
    else if (k == "--out-frames") ok = next(a.out_frames);
    else if (k == "--out-stats") ok = next(a.out_stats);
    else if (k == "--out-faces") ok = next(a.out_faces);
    else if (k == "--out-params") ok = next(a.out_params);
    else if (k == "--width") ok = nextInt(a.width);
    else if (k == "--height") ok = nextInt(a.height);
    else if (k == "--noise-w") ok = nextInt(a.noise_w);
    else if (k == "--noise-h") ok = nextInt(a.noise_h);
    else if (k == "--max-frames") ok = nextInt(a.max_frames);
    else if (k == "--postfx") a.postfx = true;
    else if (k == "--seed") {
      if (i + 1 >= argc) return false;
      a.seed = std::strtoull(argv[++i], nullptr, 10);
    } else {
      err = "未知参数: " + k;
      return false;
    }
    if (!ok) {
      err = "参数缺少取值: " + k;
      return false;
    }
  }
  if (a.frames.empty() || a.noise.empty() || a.params.empty() || a.out_frames.empty() ||
      a.out_stats.empty()) {
    err = "缺少必需参数";
    return false;
  }
  if (a.faces.empty() && a.detections.empty()) {
    err = "必须提供 --faces 或 --detections";
    return false;
  }
  if (a.width <= 0 || a.height <= 0 || a.noise_w <= 0 || a.noise_h <= 0) {
    err = "尺寸参数必须为正";
    return false;
  }
  return true;
}

bool readLines(const std::string& path, std::vector<std::string>& out, std::string& err) {
  std::string text;
  if (!readTextFile(path, text, &err)) return false;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(start, end - start);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (!line.empty()) out.push_back(line);
    if (end == text.size()) break;
    start = end + 1;
  }
  return true;
}

FaceDetection detFromJson(const JsonValue& v) {
  FaceDetection d;
  d.found = v.find("found") ? v.find("found")->asBool(true) : true;
  d.cx = static_cast<float>(v.find("cx") ? v.find("cx")->asNumber(0.0) : 0.0);
  d.cy = static_cast<float>(v.find("cy") ? v.find("cy")->asNumber(0.0) : 0.0);
  d.width_px = static_cast<float>(v.find("width_px") ? v.find("width_px")->asNumber(0.0) : 0.0);
  d.height_px = static_cast<float>(v.find("height_px") ? v.find("height_px")->asNumber(0.0) : 0.0);
  d.yaw = static_cast<float>(v.find("yaw") ? v.find("yaw")->asNumber(0.0) : 0.0);
  d.pitch = static_cast<float>(v.find("pitch") ? v.find("pitch")->asNumber(0.0) : 0.0);
  d.roll = static_cast<float>(v.find("roll") ? v.find("roll")->asNumber(0.0) : 0.0);
  d.score = static_cast<float>(v.find("score") ? v.find("score")->asNumber(1.0) : 1.0);
  return d;
}

FaceState stateFromJson(const JsonValue& v) {
  FaceState s;
  s.track_id = v.find("track_id") ? static_cast<int>(v.find("track_id")->asNumber(1.0)) : 1;
  s.found = v.find("found") ? v.find("found")->asBool(true) : true;
  s.cx = static_cast<float>(v.find("cx") ? v.find("cx")->asNumber(0.0) : 0.0);
  s.cy = static_cast<float>(v.find("cy") ? v.find("cy")->asNumber(0.0) : 0.0);
  s.width_px = static_cast<float>(v.find("width_px") ? v.find("width_px")->asNumber(0.0) : 0.0);
  s.height_px = static_cast<float>(v.find("height_px") ? v.find("height_px")->asNumber(0.0) : 0.0);
  s.yaw = static_cast<float>(v.find("yaw") ? v.find("yaw")->asNumber(0.0) : 0.0);
  s.pitch = static_cast<float>(v.find("pitch") ? v.find("pitch")->asNumber(0.0) : 0.0);
  s.roll = static_cast<float>(v.find("roll") ? v.find("roll")->asNumber(0.0) : 0.0);
  s.px_per_m = static_cast<float>(v.find("px_per_m") ? v.find("px_per_m")->asNumber(0.0) : 0.0);
  return s;
}

std::string faceToJson(const FaceState& s) {
  char buf[512];
  std::snprintf(buf, sizeof(buf),
                "{\"track_id\":%d,\"found\":%s,\"cx\":%.9g,\"cy\":%.9g,\"width_px\":%.9g,"
                "\"height_px\":%.9g,\"yaw\":%.9g,\"pitch\":%.9g,\"roll\":%.9g,\"px_per_m\":%.9g}",
                s.track_id, s.found ? "true" : "false", static_cast<double>(s.cx),
                static_cast<double>(s.cy), static_cast<double>(s.width_px),
                static_cast<double>(s.height_px), static_cast<double>(s.yaw),
                static_cast<double>(s.pitch), static_cast<double>(s.roll),
                static_cast<double>(s.px_per_m));
  return buf;
}

inline float luma(const uint8_t* p) {
  return 0.114f * static_cast<float>(p[0]) + 0.587f * static_cast<float>(p[1]) +
         0.299f * static_cast<float>(p[2]);
}

}  // namespace

int main(int argc, char** argv) {
  Args a;
  std::string err;
  if (!parseArgs(argc, argv, a, err)) {
    std::fprintf(stderr, "参数错误: %s\n", err.c_str());
    return 2;
  }

  // 参数
  std::string params_text;
  if (!readTextFile(a.params, params_text, &err)) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 2;
  }
  Params params;
  if (!parseParamsJson(params_text, params, &err)) {
    std::fprintf(stderr, "参数解析失败: %s\n", err.c_str());
    return 2;
  }
  if (!validateParams(params, &err)) {
    std::fprintf(stderr, "参数非法: %s\n", err.c_str());
    return 2;
  }
  if (!a.out_params.empty()) {
    if (!writeTextFile(a.out_params, serializeParamsJson(params, true), &err)) {
      std::fprintf(stderr, "%s\n", err.c_str());
      return 2;
    }
  }

  // 噪声纹理
  std::vector<uint8_t> noise_raw;
  if (!readBinaryFile(a.noise, noise_raw, &err)) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 2;
  }
  const size_t noise_need = static_cast<size_t>(a.noise_w) * static_cast<size_t>(a.noise_h);
  if (noise_raw.size() < noise_need) {
    std::fprintf(stderr, "噪声纹理尺寸不足\n");
    return 2;
  }
  const NoiseTexture noise =
      NoiseTexture::fromGray8(noise_raw.data(), a.noise_w, a.noise_h, a.noise_w);
  if (!noise.valid()) {
    std::fprintf(stderr, "噪声纹理无效\n");
    return 2;
  }

  // 面部状态 / 检测
  const bool use_detections = !a.detections.empty();
  std::vector<std::string> lines;
  if (!readLines(use_detections ? a.detections : a.faces, lines, err)) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 2;
  }

  // 帧
  std::vector<uint8_t> frames_raw;
  if (!readBinaryFile(a.frames, frames_raw, &err)) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 2;
  }
  const size_t frame_bytes = static_cast<size_t>(a.width) * static_cast<size_t>(a.height) * 3u;
  if (frame_bytes == 0 || frames_raw.size() < frame_bytes) {
    std::fprintf(stderr, "帧数据不足\n");
    return 2;
  }
  size_t frame_count = frames_raw.size() / frame_bytes;
  if (!lines.empty()) frame_count = std::min(frame_count, lines.size());
  if (a.max_frames > 0) frame_count = std::min(frame_count, static_cast<size_t>(a.max_frames));

  FilePtr out_frames = openFileWrite(a.out_frames);
  FilePtr out_stats = openFileWrite(a.out_stats);
  FilePtr out_faces;
  if (!a.out_faces.empty()) out_faces = openFileWrite(a.out_faces);
  if (!out_frames || !out_stats || (!a.out_faces.empty() && !out_faces)) {
    std::fprintf(stderr, "无法写入输出文件\n");
    return 2;
  }

  EffectOptions options;
  options.seed = a.seed;
  CameraMaskEffect effect(params, noise, options);

  std::vector<uint8_t> dst(frame_bytes, 0);
  double t = 0.0;
  double dt = 1.0 / 30.0;

  for (size_t i = 0; i < frame_count; ++i) {
    JsonValue line;
    if (!parseJson(lines[i], line, &err)) {
      std::fprintf(stderr, "第 %zu 行 JSON 解析失败: %s\n", i, err.c_str());
      return 2;
    }
    if (const JsonValue* tv = line.find("t")) t = tv->asNumber(t);
    if (const JsonValue* dv = line.find("dt")) dt = dv->asNumber(dt);

    FramePacket packet;
    packet.timestamp_s = t;
    packet.width = a.width;
    packet.height = a.height;

    std::vector<FaceState> faces;
    const JsonValue* arr = line.find("faces");
    if (use_detections) {
      if (arr && arr->isArray()) {
        for (const JsonValue& v : arr->items) packet.faces.push_back(detFromJson(v));
      }
      faces = effect.updateFaces(packet);
      if (out_faces) {
        std::fprintf(out_faces.get(), "{\"i\":%zu,\"faces\":[", i);
        for (size_t k = 0; k < faces.size(); ++k) {
          if (k) std::fputc(',', out_faces.get());
          std::fputs(faceToJson(faces[k]).c_str(), out_faces.get());
        }
        std::fputs("]}\n", out_faces.get());
      }
    } else {
      if (arr && arr->isArray()) {
        for (const JsonValue& v : arr->items) faces.push_back(stateFromJson(v));
      }
      effect.injectFaces(faces);
    }

    effect.step(dt);

    const uint8_t* src = frames_raw.data() + i * frame_bytes;
    RenderStats st;
    effect.renderCpu(packet, faces, src, a.width * 3, dst.data(), a.width * 3, &st);
    if (a.postfx) applyPostFx(dst.data(), a.width, a.height, a.width * 3, params, t);
    std::fwrite(dst.data(), 1, frame_bytes, out_frames.get());

    // 逐帧统计（只依赖源帧与输出帧，跨实现可比）
    const RectI region = st.region;
    double sum_luma_src = 0.0;
    double sum_luma_out = 0.0;
    double sum_abs_diff = 0.0;
    double max_abs_diff = 0.0;
    double sum_abs_diff_outside = 0.0;
    long long darkened = 0;
    long long region_px = 0;
    long long outside_px = 0;
    for (int y = 0; y < a.height; ++y) {
      for (int x = 0; x < a.width; ++x) {
        const size_t off = (static_cast<size_t>(y) * static_cast<size_t>(a.width) +
                            static_cast<size_t>(x)) * 3u;
        const uint8_t* ps = src + off;
        const uint8_t* pd = dst.data() + off;
        const bool in_region = !region.empty() && x >= region.x0 && x < region.x1 &&
                               y >= region.y0 && y < region.y1;
        double d = 0.0;
        for (int c = 0; c < 3; ++c) {
          d += std::fabs(static_cast<double>(pd[c]) - static_cast<double>(ps[c]));
        }
        d /= 3.0;
        if (in_region) {
          ++region_px;
          sum_luma_src += luma(ps);
          sum_luma_out += luma(pd);
          sum_abs_diff += d;
          if (d > max_abs_diff) max_abs_diff = d;
          if (luma(pd) < luma(ps) - 8.f) ++darkened;
        } else {
          ++outside_px;
          sum_abs_diff_outside += d;
        }
      }
    }

    std::fprintf(
        out_stats.get(),
        "{\"i\":%zu,\"t\":%.9g,\"dt\":%.9g,\"e0_particles\":%d,\"e1_particles\":%d,"
        "\"e0_quads\":%d,\"e1_quads\":%d,\"region\":[%d,%d,%d,%d],\"region_area\":%lld,"
        "\"cover_area\":%.9g,\"mean_disp\":%.9g,\"max_disp\":%.9g,"
        "\"mean_luma_src_region\":%.9g,\"mean_luma_out_region\":%.9g,"
        "\"mean_abs_diff_region\":%.9g,\"max_abs_diff_region\":%.9g,"
        "\"mean_abs_diff_outside\":%.9g,\"darkened_fraction\":%.9g}\n",
        i, t, dt, effect.e0ParticleCount(), effect.e1ParticleCount(), st.e0_quads, st.e1_quads,
        region.x0, region.y0, region.x1, region.y1, region.area(), st.cover_area, st.mean_disp,
        st.max_disp, region_px > 0 ? sum_luma_src / static_cast<double>(region_px) : 0.0,
        region_px > 0 ? sum_luma_out / static_cast<double>(region_px) : 0.0,
        region_px > 0 ? sum_abs_diff / static_cast<double>(region_px) : 0.0, max_abs_diff,
        outside_px > 0 ? sum_abs_diff_outside / static_cast<double>(outside_px) : 0.0,
        region_px > 0 ? static_cast<double>(darkened) / static_cast<double>(region_px) : 0.0);

    t += dt;
  }

  std::fflush(out_frames.get());
  std::fflush(out_stats.get());
  if (out_faces) std::fflush(out_faces.get());
  std::printf("已处理 %zu 帧 -> %s\n", frame_count, a.out_frames.c_str());
  return 0;
}
