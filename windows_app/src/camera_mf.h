// Media Foundation 视频采集：摄像头设备与视频文件。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <windows.h>

namespace camera_mask_win {

// MFVideoFormat_RGB32 实际为 BGRA 字节序。
struct VideoFrame {
  int width = 0;
  int height = 0;
  int stride = 0;             // 每行字节数（>= width * 4）
  std::vector<uint8_t> bgra;  // BGRA8
  int64_t timestamp_100ns = 0;
};

struct CaptureDeviceInfo {
  std::wstring friendly_name;
  std::wstring symbolic_link;
};

class MfCapture {
 public:
  enum class ReadResult { Ok, NoSample, EndOfStream, DeviceRemoved, Error };

  MfCapture();
  ~MfCapture();

  MfCapture(const MfCapture&) = delete;
  MfCapture& operator=(const MfCapture&) = delete;

  static std::vector<CaptureDeviceInfo> enumerateDevices();

  bool openDevice(const CaptureDeviceInfo& device, int preferred_width, int preferred_height,
                  std::string* error = nullptr);
  bool openFile(const std::wstring& path, std::string* error = nullptr);
  void close();
  bool isOpen() const { return open_; }

  ReadResult readFrame(VideoFrame& out);

  int width() const { return width_; }
  int height() const { return height_; }
  // 源帧率（由所选原生媒体类型读取；未知时为 0）。
  double fps() const { return fps_; }
  // 源时长（100ns 单位；摄像头为 0）。
  int64_t duration100ns() const { return duration_100ns_; }
  const std::string& lastError() const { return last_error_; }

 private:
  bool openWithReader(void* source_reader, int preferred_width, int preferred_height,
                      std::string* error);

  void* reader_ = nullptr;  // IMFSourceReader*（已 AddRef）
  void* source_ = nullptr;  // IMFMediaSource*（已 AddRef，仅设备模式）
  int width_ = 0;
  int height_ = 0;
  double fps_ = 0.0;
  int64_t duration_100ns_ = 0;
  bool open_ = false;
  std::string last_error_;
};

}  // namespace camera_mask_win
