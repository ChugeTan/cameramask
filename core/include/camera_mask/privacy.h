// 隐私状态（对应 spec/visual_spec_v1.md 第 11 节）。
// 不提供保存人脸 embedding、记录原始帧或上传帧的能力：对应访问器恒为 false。
#pragma once

namespace camera_mask {

struct PrivacyState {
  bool masking_enabled = true;   // 遮蔽总开关
  bool recording_active = false; // 录像必须由用户显式开始
};

class PrivacyGuard {
 public:
  void setMaskingEnabled(bool on) { state_.masking_enabled = on; }
  bool maskingEnabled() const { return state_.masking_enabled; }

  // 录像只能通过显式调用开始；没有隐式开启路径。
  bool requestRecordingStart() {
    state_.recording_active = true;
    return true;
  }
  void stopRecording() { state_.recording_active = false; }
  bool recordingActive() const { return state_.recording_active; }

  const PrivacyState& state() const { return state_; }

  // 不变量：核心不保存人脸 embedding、不记录原始帧、不上传帧。
  static bool embeddingsStored() { return false; }
  static bool rawFramesLogged() { return false; }
  static bool framesUploaded() { return false; }

 private:
  PrivacyState state_;
};

}  // namespace camera_mask
