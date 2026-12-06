#include "camera_mask/tracker.h"

#include <algorithm>
#include <cmath>

namespace camera_mask {
namespace {

struct Candidate {
  int track = -1;
  int det = -1;
  double cost = 0.0;
};

}  // namespace

FaceAssociator::FaceAssociator(const AssociationParams& p) : p_(p) {}

void FaceAssociator::reset() {
  tracks_.clear();
  next_id_ = 1;
}

std::vector<Track> FaceAssociator::update(const std::vector<FaceDetection>& detections, double t) {
  std::vector<int> valid;
  for (size_t i = 0; i < detections.size(); ++i) {
    if (detections[i].found && detections[i].width_px > 0.f) valid.push_back(static_cast<int>(i));
  }

  std::vector<Candidate> cands;
  for (size_t ti = 0; ti < tracks_.size(); ++ti) {
    const Track& tr = tracks_[ti];
    for (int di : valid) {
      const FaceDetection& d = detections[static_cast<size_t>(di)];
      const double avg_w = 0.5 * (static_cast<double>(tr.det.width_px) + static_cast<double>(d.width_px));
      if (avg_w <= 1e-6) continue;
      const double dist = std::hypot(static_cast<double>(d.cx) - static_cast<double>(tr.det.cx),
                                     static_cast<double>(d.cy) - static_cast<double>(tr.det.cy));
      const double ratio = static_cast<double>(d.width_px) / static_cast<double>(tr.det.width_px);
      if (dist > static_cast<double>(p_.gate_center_ratio) * avg_w) continue;
      if (ratio > static_cast<double>(p_.gate_scale_ratio) ||
          ratio < 1.0 / static_cast<double>(p_.gate_scale_ratio)) {
        continue;
      }
      Candidate c;
      c.track = static_cast<int>(ti);
      c.det = di;
      c.cost = dist / avg_w;
      cands.push_back(c);
    }
  }

  std::stable_sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
    if (a.cost != b.cost) return a.cost < b.cost;
    if (a.track != b.track) return a.track < b.track;
    return a.det < b.det;
  });

  std::vector<bool> track_used(tracks_.size(), false);
  std::vector<bool> det_used(detections.size(), false);
  for (const Candidate& c : cands) {
    if (track_used[static_cast<size_t>(c.track)]) continue;
    if (det_used[static_cast<size_t>(c.det)]) continue;
    track_used[static_cast<size_t>(c.track)] = true;
    det_used[static_cast<size_t>(c.det)] = true;
    Track& tr = tracks_[static_cast<size_t>(c.track)];
    tr.det = detections[static_cast<size_t>(c.det)];
    tr.last_seen_s = t;
    tr.missed = 0;
    tr.hits += 1;
  }

  // 未匹配的检测 -> 新轨迹。
  for (int di : valid) {
    if (det_used[static_cast<size_t>(di)]) continue;
    Track tr;
    tr.id = next_id_++;
    tr.det = detections[static_cast<size_t>(di)];
    tr.last_seen_s = t;
    tr.missed = 0;
    tr.hits = 1;
    tracks_.push_back(tr);
  }

  // 未匹配的轨迹 -> 丢失计数，超限剔除。
  std::vector<Track> kept;
  kept.reserve(tracks_.size());
  for (size_t i = 0; i < tracks_.size(); ++i) {
    Track tr = tracks_[i];
    if (i < track_used.size() && !track_used[i]) {
      tr.missed += 1;
    }
    const bool too_many = tr.missed > p_.max_missed;
    const bool too_old = (t - tr.last_seen_s) > p_.max_age_s;
    if (too_many || too_old) continue;
    kept.push_back(tr);
  }
  tracks_ = kept;
  return tracks_;
}

}  // namespace camera_mask
