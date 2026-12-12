#include "face_tracker.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace camera_mask_host {
namespace {

constexpr int kPoints = 5;
constexpr int kRoiMargin = 6;  // 关键点包围盒之外额外保留的像素（LK 窗口 + 余量）

// 图像视图：整帧，或帧中的一块片段（ox/oy 为片段左上角在帧中的坐标）。
struct ImageView {
  const uint8_t* data = nullptr;
  int w = 0;
  int h = 0;
  int stride = 0;
  int ox = 0;
  int oy = 0;
};

inline bool inside(const ImageView& v, float x, float y) {
  const float lx = x - static_cast<float>(v.ox);
  const float ly = y - static_cast<float>(v.oy);
  return lx >= 1.f && ly >= 1.f && lx <= static_cast<float>(v.w) - 2.f &&
         ly <= static_cast<float>(v.h) - 2.f;
}

// 双线性采样 BGR 之和（近似灰度，够光流用）。
inline float sampleGray(const ImageView& v, float x, float y) {
  if (v.w < 2 || v.h < 2) return 0.f;
  const float lx =
      std::min(std::max(x - static_cast<float>(v.ox), 0.f), static_cast<float>(v.w) - 1.001f);
  const float ly =
      std::min(std::max(y - static_cast<float>(v.oy), 0.f), static_cast<float>(v.h) - 1.001f);
  const int x0 = static_cast<int>(lx);
  const int y0 = static_cast<int>(ly);
  const float fx = lx - static_cast<float>(x0);
  const float fy = ly - static_cast<float>(y0);
  const uint8_t* r0 = v.data + static_cast<size_t>(y0) * static_cast<size_t>(v.stride) +
                      static_cast<size_t>(x0) * 3u;
  const uint8_t* r1 = r0 + v.stride;
  const float a = static_cast<float>(r0[0] + r0[1] + r0[2]);
  const float b = static_cast<float>(r0[3] + r0[4] + r0[5]);
  const float c = static_cast<float>(r1[0] + r1[1] + r1[2]);
  const float d = static_cast<float>(r1[3] + r1[4] + r1[5]);
  return (a + (b - a) * fx) * (1.f - fy) + (c + (d - c) * fx) * fy;
}

// Lucas–Kanade：a 中 (px, py) 的窗口对应 b 中 (px+u, py+v)，迭代求 (u, v)。
bool lkSolve(const ImageView& a, const ImageView& b, float px, float py, float& u, float& v,
             int radius, int iterations) {
  for (int it = 0; it < iterations; ++it) {
    float sxx = 0.f;
    float sxy = 0.f;
    float syy = 0.f;
    float sxt = 0.f;
    float syt = 0.f;
    for (int j = -radius; j <= radius; ++j) {
      const float y = py + static_cast<float>(j);
      for (int i = -radius; i <= radius; ++i) {
        const float x = px + static_cast<float>(i);
        if (!inside(a, x, y)) continue;
        const float i0 = sampleGray(a, x, y);
        const float ix =
            0.5f * (sampleGray(a, x + 1.f, y) - sampleGray(a, x - 1.f, y));
        const float iy =
            0.5f * (sampleGray(a, x, y + 1.f) - sampleGray(a, x, y - 1.f));
        const float dt = sampleGray(b, x + u, y + v) - i0;
        sxx += ix * ix;
        sxy += ix * iy;
        syy += iy * iy;
        sxt += ix * dt;
        syt += iy * dt;
      }
    }
    const float det = sxx * syy - sxy * sxy;
    if (std::fabs(det) < 1e-6f) return false;
    const float du = -(syy * sxt - sxy * syt) / det;
    const float dv = -(-sxy * sxt + sxx * syt) / det;
    u += du;
    v += dv;
    if (du * du + dv * dv < 1e-4f) break;
  }
  return true;
}

// 单点跟踪 + 前后向一致性校验：prev 中 (px, py) 在 cur 中的位置。
bool trackPoint(const ImageView& prev, const ImageView& cur, float px, float py, float guess_x,
                float guess_y, const FaceTrackOptions& opt, float& ox, float& oy) {
  float u = guess_x;
  float v = guess_y;
  if (!lkSolve(prev, cur, px, py, u, v, opt.window_radius, opt.iterations)) return false;
  float bx = -u;
  float by = -v;
  if (!lkSolve(cur, prev, px + u, py + v, bx, by, opt.window_radius, opt.iterations)) return false;
  const float ex = u + bx;  // 正向位移 + 反向位移，应互相抵消
  const float ey = v + by;
  if (ex * ex + ey * ey > opt.fb_threshold * opt.fb_threshold) return false;
  ox = px + u;
  oy = py + v;
  return true;
}

float iouBox(const YunetDetector::RawFace& a, const YunetDetector::RawFace& b) {
  const float x0 = std::max(a.x, b.x);
  const float y0 = std::max(a.y, b.y);
  const float x1 = std::min(a.x + a.w, b.x + b.w);
  const float y1 = std::min(a.y + a.h, b.y + b.h);
  const float inter = std::max(0.f, x1 - x0) * std::max(0.f, y1 - y0);
  const float uni = a.w * a.h + b.w * b.h - inter;
  return uni > 0.f ? inter / uni : 0.f;
}

}  // namespace

FaceTracker::FaceTracker(const FaceTrackOptions& options) : opt_(options) {}

void FaceTracker::reset() {
  tracks_.clear();
  has_frame_ = false;
  since_detect_ = 0;
  frame_count_ = 0;
  detect_count_ = 0;
}

void FaceTracker::update(YunetDetector* detector, const uint8_t* bgr, int width, int height,
                         int stride, std::vector<camera_mask::FaceDetection>& out) {
  out.clear();
  if (!bgr || width <= 0 || height <= 0 || stride < width * 3) {
    reset();
    return;
  }
  frame_count_ += 1;

  const int interval = std::max(1, opt_.keyframe_interval);
  bool need_detect = !detector || !detector->valid() || !has_frame_ || width != last_w_ ||
                     height != last_h_ || stride != last_stride_ || since_detect_ >= interval - 1;
  if (!need_detect && !trackAll(bgr, width, height, stride)) need_detect = true;

  if (need_detect) {
    detectAll(detector, bgr, width, height, stride);
    since_detect_ = 0;
    detect_count_ += 1;
  } else {
    since_detect_ += 1;
  }
  for (Track& t : tracks_) grabRoi(t, bgr, width, height, stride);
  last_w_ = width;
  last_h_ = height;
  last_stride_ = stride;
  has_frame_ = true;

  const DetectorCalibration calibration =
      detector ? detector->calibration() : DetectorCalibration();
  out.reserve(tracks_.size());
  for (const Track& t : tracks_) out.push_back(faceDetectionFromRaw(t.raw, calibration));
}

bool FaceTracker::trackAll(const uint8_t* bgr, int width, int height, int stride) {
  ImageView cur;
  cur.data = bgr;
  cur.w = width;
  cur.h = height;
  cur.stride = stride;
  for (Track& t : tracks_) {
    if (t.roi_w < 2 || t.roi_h < 2) return false;
    ImageView prev;
    prev.data = t.roi.data();
    prev.w = t.roi_w;
    prev.h = t.roi_h;
    prev.stride = t.roi_w * 3;
    prev.ox = t.roi_x;
    prev.oy = t.roi_y;

    const YunetDetector::RawFace old = t.raw;
    bool ok[kPoints] = {false};
    float pos[10] = {0.f};
    int good = 0;
    for (int n = 0; n < kPoints; ++n) {
      ok[n] = trackPoint(prev, cur, old.kps[2 * n], old.kps[2 * n + 1], t.vel[2 * n],
                         t.vel[2 * n + 1], opt_, pos[2 * n], pos[2 * n + 1]);
      if (ok[n]) ++good;
    }
    if (good < 3) return false;

    // 相似变换（最小二乘，无镜像）：dst ≈ [[A, -B], [B, A]] * src + (tx, ty)。
    float sx = 0.f;
    float sy = 0.f;
    float dx = 0.f;
    float dy = 0.f;
    for (int n = 0; n < kPoints; ++n) {
      if (!ok[n]) continue;
      sx += old.kps[2 * n];
      sy += old.kps[2 * n + 1];
      dx += pos[2 * n];
      dy += pos[2 * n + 1];
    }
    const float inv = 1.f / static_cast<float>(good);
    sx *= inv;
    sy *= inv;
    dx *= inv;
    dy *= inv;
    float a = 0.f;
    float b = 0.f;
    float den = 0.f;
    for (int n = 0; n < kPoints; ++n) {
      if (!ok[n]) continue;
      const float px = old.kps[2 * n] - sx;
      const float py = old.kps[2 * n + 1] - sy;
      const float qx = pos[2 * n] - dx;
      const float qy = pos[2 * n + 1] - dy;
      a += qx * px + qy * py;
      b += qy * px - qx * py;
      den += px * px + py * py;
    }
    if (den < 1e-3f) return false;
    const float A = a / den;
    const float B = b / den;
    const float scale = std::sqrt(A * A + B * B);
    if (scale < opt_.min_scale || scale > opt_.max_scale) return false;
    const float tx = dx - (A * sx - B * sy);
    const float ty = dy - (B * sx + A * sy);

    // 包围盒四角变换后取外接矩形。
    const float cx[4] = {old.x, old.x + old.w, old.x + old.w, old.x};
    const float cy[4] = {old.y, old.y, old.y + old.h, old.y + old.h};
    float min_x = 1e9f;
    float min_y = 1e9f;
    float max_x = -1e9f;
    float max_y = -1e9f;
    for (int c = 0; c < 4; ++c) {
      const float qx = A * cx[c] - B * cy[c] + tx;
      const float qy = B * cx[c] + A * cy[c] + ty;
      min_x = std::min(min_x, qx);
      min_y = std::min(min_y, qy);
      max_x = std::max(max_x, qx);
      max_y = std::max(max_y, qy);
    }
    if (max_x - min_x < 2.f || max_y - min_y < 2.f) return false;
    if (max_x < 0.f || max_y < 0.f || min_x > static_cast<float>(width) ||
        min_y > static_cast<float>(height)) {
      return false;  // 已出画
    }

    YunetDetector::RawFace next = old;
    next.x = min_x;
    next.y = min_y;
    next.w = max_x - min_x;
    next.h = max_y - min_y;
    for (int n = 0; n < kPoints; ++n) {
      if (!ok[n]) {
        const float px = old.kps[2 * n];
        const float py = old.kps[2 * n + 1];
        pos[2 * n] = A * px - B * py + tx;
        pos[2 * n + 1] = B * px + A * py + ty;
      }
      next.kps[2 * n] = pos[2 * n];
      next.kps[2 * n + 1] = pos[2 * n + 1];
      t.vel[2 * n] = pos[2 * n] - old.kps[2 * n];
      t.vel[2 * n + 1] = pos[2 * n + 1] - old.kps[2 * n + 1];
    }
    t.raw = next;
  }
  return true;
}

void FaceTracker::detectAll(YunetDetector* detector, const uint8_t* bgr, int width, int height,
                            int stride) {
  std::vector<camera_mask::FaceDetection> dets;
  if (!detector || !detector->detect(bgr, width, height, stride, dets)) {
    tracks_.clear();
    return;
  }
  const std::vector<YunetDetector::RawFace>& raw = detector->lastRaw();
  // 与现有轨迹按 IoU 关联并继承速度估计；未匹配的检测新建轨迹。
  std::vector<bool> used(tracks_.size(), false);
  std::vector<Track> next;
  next.reserve(raw.size());
  for (const YunetDetector::RawFace& r : raw) {
    int best = -1;
    float best_iou = 0.2f;
    for (size_t i = 0; i < tracks_.size(); ++i) {
      if (used[i]) continue;
      const float iou = iouBox(tracks_[i].raw, r);
      if (iou > best_iou) {
        best_iou = iou;
        best = static_cast<int>(i);
      }
    }
    Track nt;
    nt.raw = r;
    if (best >= 0) {
      used[static_cast<size_t>(best)] = true;
      std::memcpy(nt.vel, tracks_[static_cast<size_t>(best)].vel, sizeof(nt.vel));
    }
    next.push_back(nt);
  }
  tracks_.swap(next);
}

void FaceTracker::grabRoi(Track& track, const uint8_t* bgr, int width, int height, int stride) {
  float min_x = 1e9f;
  float min_y = 1e9f;
  float max_x = -1e9f;
  float max_y = -1e9f;
  for (int n = 0; n < kPoints; ++n) {
    min_x = std::min(min_x, track.raw.kps[2 * n]);
    min_y = std::min(min_y, track.raw.kps[2 * n + 1]);
    max_x = std::max(max_x, track.raw.kps[2 * n]);
    max_y = std::max(max_y, track.raw.kps[2 * n + 1]);
  }
  const int margin = opt_.window_radius + kRoiMargin;
  const int x0 = std::max(0, static_cast<int>(std::floor(min_x)) - margin);
  const int y0 = std::max(0, static_cast<int>(std::floor(min_y)) - margin);
  const int x1 = std::min(width, static_cast<int>(std::ceil(max_x)) + margin + 1);
  const int y1 = std::min(height, static_cast<int>(std::ceil(max_y)) + margin + 1);
  track.roi_x = x0;
  track.roi_y = y0;
  track.roi_w = std::max(0, x1 - x0);
  track.roi_h = std::max(0, y1 - y0);
  const size_t row_bytes = static_cast<size_t>(track.roi_w) * 3u;
  track.roi.resize(row_bytes * static_cast<size_t>(track.roi_h));
  for (int y = 0; y < track.roi_h; ++y) {
    std::memcpy(track.roi.data() + static_cast<size_t>(y) * row_bytes,
                bgr + static_cast<size_t>(y0 + y) * static_cast<size_t>(stride) +
                    static_cast<size_t>(x0) * 3u,
                row_bytes);
  }
}

}  // namespace camera_mask_host
