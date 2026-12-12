#include "onnx_yunet_detector.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include <onnxruntime_cxx_api.h>

#include "camera_mask/file_io.h"

namespace camera_mask_host {
namespace {

struct Candidate {
  float x = 0.f;
  float y = 0.f;
  float w = 0.f;
  float h = 0.f;
  float kps[10] = {0.f};
  float score = 0.f;
};

float iouOf(const Candidate& a, const Candidate& b) {
  const float x0 = std::max(a.x, b.x);
  const float y0 = std::max(a.y, b.y);
  const float x1 = std::min(a.x + a.w, b.x + b.w);
  const float y1 = std::min(a.y + a.h, b.y + b.h);
  const float inter = std::max(0.f, x1 - x0) * std::max(0.f, y1 - y0);
  const float uni = a.w * a.h + b.w * b.h - inter;
  return uni > 0.f ? inter / uni : 0.f;
}

void applyNms(std::vector<Candidate>& cands, float nms_threshold, int top_k) {
  std::stable_sort(cands.begin(), cands.end(),
                   [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
  std::vector<Candidate> keep;
  for (const Candidate& c : cands) {
    bool suppressed = false;
    for (const Candidate& k : keep) {
      if (iouOf(c, k) > nms_threshold) {
        suppressed = true;
        break;
      }
    }
    if (suppressed) continue;
    keep.push_back(c);
    if (top_k > 0 && static_cast<int>(keep.size()) >= top_k) break;
  }
  cands.swap(keep);
}

}  // namespace

struct YunetDetector::Impl {
  Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "camera_mask_yunet"};
  Ort::SessionOptions session_options;
  std::unique_ptr<Ort::Session> session;
  Ort::MemoryInfo memory_info = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
  std::string input_name;
  std::vector<std::string> output_names;
  std::wstring wide_path;  // 仅 Windows 宽字符路径构造时使用
};

YunetDetector::YunetDetector(const std::string& model_path_utf8,
                             const DetectorCalibration& calibration, const YunetOptions& options)
    : impl_(new Impl()), calibration_(calibration), options_(options) {
  std::string err;
  if (!camera_mask::readBinaryFile(model_path_utf8, model_bytes_, &err)) {
    last_error_ = err;
    return;
  }
  initSession();
}

YunetDetector::YunetDetector(const void* model_data, size_t model_size,
                             const DetectorCalibration& calibration, const YunetOptions& options)
    : impl_(new Impl()), calibration_(calibration), options_(options) {
  if (!model_data || model_size == 0) {
    last_error_ = "模型数据为空";
    return;
  }
  const uint8_t* p = static_cast<const uint8_t*>(model_data);
  model_bytes_.assign(p, p + model_size);
  initSession();
}

#ifdef _WIN32
YunetDetector::YunetDetector(const std::wstring& model_path, const DetectorCalibration& calibration,
                             const YunetOptions& options)
    : impl_(new Impl()), calibration_(calibration), options_(options) {
  impl_->wide_path = model_path;
  initSession();
}
#endif

void YunetDetector::initSession() {
  try {
    impl_->session_options.SetIntraOpNumThreads(std::max(1, options_.intra_op_threads));
    impl_->session_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
#ifdef _WIN32
    if (!impl_->wide_path.empty()) {
      impl_->session.reset(
          new Ort::Session(impl_->env, impl_->wide_path.c_str(), impl_->session_options));
    } else
#endif
    {
      impl_->session.reset(new Ort::Session(impl_->env, model_bytes_.data(), model_bytes_.size(),
                                            impl_->session_options));
    }

    Ort::AllocatorWithDefaultOptions alloc;
    if (impl_->session->GetInputCount() != 1) {
      last_error_ = "模型输入数量异常（应为 1）";
      return;
    }
    impl_->input_name = impl_->session->GetInputNameAllocated(0, alloc).get();
    const size_t n_out = impl_->session->GetOutputCount();
    impl_->output_names.reserve(n_out);
    for (size_t i = 0; i < n_out; ++i) {
      impl_->output_names.push_back(impl_->session->GetOutputNameAllocated(i, alloc).get());
    }
  } catch (const Ort::Exception& e) {
    last_error_ = std::string("ONNX Runtime: ") + e.what();
  } catch (const std::exception& e) {
    last_error_ = e.what();
  }
}

YunetDetector::~YunetDetector() = default;

bool YunetDetector::valid() const {
  return impl_ && impl_->session && last_error_.empty();
}

bool YunetDetector::detect(const uint8_t* bgr, int width, int height, int stride,
                           std::vector<camera_mask::FaceDetection>& out) {
  out.clear();
  last_raw_.clear();
  if (!valid() || !bgr || width <= 0 || height <= 0 || stride < width * 3) return false;

  // 输入补齐到 32 的倍数（向右、向下补边），与 OpenCV padWithDivisor 一致。
  const int pad_w = ((width - 1) / 32 + 1) * 32;
  const int pad_h = ((height - 1) / 32 + 1) * 32;
  const size_t plane = static_cast<size_t>(pad_w) * static_cast<size_t>(pad_h);
  input_.assign(plane * 3u, 0.f);
  float* ch_b = input_.data();
  float* ch_g = ch_b + plane;
  float* ch_r = ch_g + plane;
  for (int y = 0; y < height; ++y) {
    const uint8_t* row = bgr + static_cast<size_t>(y) * static_cast<size_t>(stride);
    const size_t base = static_cast<size_t>(y) * static_cast<size_t>(pad_w);
    for (int x = 0; x < width; ++x) {
      ch_b[base + static_cast<size_t>(x)] = static_cast<float>(row[x * 3 + 0]);
      ch_g[base + static_cast<size_t>(x)] = static_cast<float>(row[x * 3 + 1]);
      ch_r[base + static_cast<size_t>(x)] = static_cast<float>(row[x * 3 + 2]);
    }
  }

  const int64_t shape[4] = {1, 3, pad_h, pad_w};
  Ort::Value input_tensor = Ort::Value::CreateTensor<float>(
      impl_->memory_info, input_.data(), input_.size(), shape, 4);

  std::vector<const char*> in_names{impl_->input_name.c_str()};
  std::vector<const char*> out_names;
  out_names.reserve(impl_->output_names.size());
  for (const std::string& n : impl_->output_names) out_names.push_back(n.c_str());

  std::vector<Ort::Value> outputs;
  try {
    outputs = impl_->session->Run(Ort::RunOptions{nullptr}, in_names.data(), &input_tensor, 1,
                                  out_names.data(), out_names.size());
  } catch (const Ort::Exception& e) {
    last_error_ = std::string("ONNX Runtime 推理失败: ") + e.what();
    return false;
  }

  auto findOutput = [this](const std::string& name) -> int {
    for (size_t i = 0; i < impl_->output_names.size(); ++i) {
      if (impl_->output_names[i] == name) return static_cast<int>(i);
    }
    return -1;
  };

  std::vector<Candidate> cands;
  const int strides[3] = {8, 16, 32};
  for (int si = 0; si < 3; ++si) {
    const int s = strides[si];
    const std::string suffix = std::to_string(s);
    const int i_cls = findOutput("cls_" + suffix);
    const int i_obj = findOutput("obj_" + suffix);
    const int i_bbox = findOutput("bbox_" + suffix);
    const int i_kps = findOutput("kps_" + suffix);
    if (i_cls < 0 || i_obj < 0 || i_bbox < 0 || i_kps < 0) {
      last_error_ = "模型输出缺少必需张量（cls/obj/bbox/kps）";
      return false;
    }
    const int cols = pad_w / s;
    const int rows = pad_h / s;
    const float* cls = outputs[static_cast<size_t>(i_cls)].GetTensorData<float>();
    const float* obj = outputs[static_cast<size_t>(i_obj)].GetTensorData<float>();
    const float* bbox = outputs[static_cast<size_t>(i_bbox)].GetTensorData<float>();
    const float* kps = outputs[static_cast<size_t>(i_kps)].GetTensorData<float>();
    for (int r = 0; r < rows; ++r) {
      for (int c = 0; c < cols; ++c) {
        const size_t idx = static_cast<size_t>(r) * static_cast<size_t>(cols) +
                           static_cast<size_t>(c);
        const float cs = std::min(1.f, std::max(0.f, cls[idx]));
        const float os = std::min(1.f, std::max(0.f, obj[idx]));
        const float score = std::sqrt(cs * os);
        if (score < options_.score_threshold) continue;
        Candidate cd;
        const float cx = (static_cast<float>(c) + bbox[idx * 4 + 0]) * static_cast<float>(s);
        const float cy = (static_cast<float>(r) + bbox[idx * 4 + 1]) * static_cast<float>(s);
        cd.w = std::exp(bbox[idx * 4 + 2]) * static_cast<float>(s);
        cd.h = std::exp(bbox[idx * 4 + 3]) * static_cast<float>(s);
        cd.x = cx - cd.w * 0.5f;
        cd.y = cy - cd.h * 0.5f;
        for (int n = 0; n < 5; ++n) {
          cd.kps[2 * n] = (kps[idx * 10 + 2 * n] + static_cast<float>(c)) * static_cast<float>(s);
          cd.kps[2 * n + 1] =
              (kps[idx * 10 + 2 * n + 1] + static_cast<float>(r)) * static_cast<float>(s);
        }
        cd.score = score;
        cands.push_back(cd);
      }
    }
  }

  applyNms(cands, options_.nms_threshold, options_.top_k);

  for (const Candidate& c : cands) {
    RawFace raw;
    raw.x = c.x;
    raw.y = c.y;
    raw.w = c.w;
    raw.h = c.h;
    for (int i = 0; i < 10; ++i) raw.kps[i] = c.kps[i];
    raw.score = c.score;
    last_raw_.push_back(raw);
    out.push_back(faceDetectionFromRaw(raw, calibration_));
  }
  return true;
}

camera_mask::FaceDetection faceDetectionFromRaw(const YunetDetector::RawFace& c,
                                                const DetectorCalibration& calibration) {
  // 5 点：0 右眼、1 左眼、2 鼻尖、3 右嘴角、4 左嘴角（图像坐标）。
  const float ex0 = c.kps[0];
  const float ey0 = c.kps[1];
  const float ex1 = c.kps[2];
  const float ey1 = c.kps[3];
  const float nx = c.kps[4];
  const float ny = c.kps[5];
  const float mx0 = c.kps[6];
  const float my0 = c.kps[7];
  const float mx1 = c.kps[8];
  const float my1 = c.kps[9];
  // 按图像 x 排序确定左右眼，避免依赖模型对"右/左"的命名约定。
  float lx = ex0;
  float ly = ey0;
  float rx = ex1;
  float ry = ey1;
  if (ex1 < ex0) {
    lx = ex1;
    ly = ey1;
    rx = ex0;
    ry = ey0;
  }
  const float iod = std::max(1e-3f, std::hypot(rx - lx, ry - ly));
  const float eye_mid_x = (lx + rx) * 0.5f;
  const float eye_mid_y = (ly + ry) * 0.5f;
  const float mouth_mid_y = (my0 + my1) * 0.5f;

  const float bbox_cx = c.x + c.w * 0.5f;
  const float bbox_cy = c.y + c.h * 0.5f;

  camera_mask::FaceDetection d;
  d.found = true;
  d.score = c.score;
  d.width_px = calibration.width_from_bbox * c.w + calibration.width_from_iod * iod;
  d.height_px = calibration.height_from_bbox * c.h;
  d.cx = bbox_cx + calibration.center_x_offset * c.w;
  d.cy = bbox_cy + calibration.center_y_offset * c.h;

  // 姿态（5 点几何估计，符号与增益由标定校正到 MediaPipe 口径）：
  //   roll  = 眼线倾角
  //   yaw   = atan2(鼻尖相对两眼中点的水平偏移 / yaw_iod_scale, 眼距)
  //   pitch = (鼻-眼距)/(嘴-鼻距) - pitch_ratio_neutral（线性，便于标定拟合）
  const float roll = std::atan2(ry - ly, rx - lx);
  const float yaw =
      std::atan2((nx - eye_mid_x) / std::max(1e-3f, calibration.yaw_iod_scale), iod);
  const float d1 = std::max(1e-3f, ny - eye_mid_y);
  const float d2 = std::max(1e-3f, mouth_mid_y - ny);
  const float pitch = d1 / d2 - calibration.pitch_ratio_neutral;

  d.roll = calibration.roll_sign * calibration.roll_gain * roll;
  d.yaw = calibration.yaw_sign * calibration.yaw_gain * yaw;
  d.pitch = calibration.pitch_sign * calibration.pitch_gain * pitch;
  return d;
}

}  // namespace camera_mask_host
