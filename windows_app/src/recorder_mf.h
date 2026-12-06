// Media Foundation 录像：把 BGRA 帧编码为 MP4（H.264）。
// 录像只能由用户显式开始（见 App::toggleRecord）。
#pragma once

#include <cstdint>
#include <string>

#include <windows.h>

namespace camera_mask_win {

class MfRecorder {
 public:
  MfRecorder();
  ~MfRecorder();

  MfRecorder(const MfRecorder&) = delete;
  MfRecorder& operator=(const MfRecorder&) = delete;

  bool start(const std::wstring& path, int width, int height, int fps,
             std::string* error = nullptr);
  bool writeFrame(const uint8_t* bgra, int width, int height, int stride,
                  std::string* error = nullptr);
  void stop();
  bool isRecording() const { return recording_; }
  const std::string& lastError() const { return last_error_; }

 private:
  void* writer_ = nullptr;  // IMFSinkWriter*（已 AddRef）
  DWORD stream_index_ = 0;
  int width_ = 0;
  int height_ = 0;
  int fps_ = 30;
  int64_t frame_index_ = 0;
  bool recording_ = false;
  std::string last_error_;
};

}  // namespace camera_mask_win
