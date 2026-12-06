#include "camera_mf.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#include <propvarutil.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace camera_mask_win {
namespace {

// Media Foundation 运行时（进程内一次）。
class MfRuntime {
 public:
  MfRuntime() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
  }
  ~MfRuntime() {
    MFShutdown();
    CoUninitialize();
  }
};

void ensureRuntime() {
  static MfRuntime runtime;
  (void)runtime;
}

std::string hrText(HRESULT hr) {
  char buf[32];
  snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
  return buf;
}

}  // namespace

MfCapture::MfCapture() { ensureRuntime(); }

MfCapture::~MfCapture() { close(); }

std::vector<CaptureDeviceInfo> MfCapture::enumerateDevices() {
  ensureRuntime();
  std::vector<CaptureDeviceInfo> out;
  ComPtr<IMFAttributes> attrs;
  if (FAILED(MFCreateAttributes(&attrs, 1))) return out;
  attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                 MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

  IMFActivate** activates = nullptr;
  UINT32 count = 0;
  if (FAILED(MFEnumDeviceSources(attrs.Get(), &activates, &count))) return out;

  for (UINT32 i = 0; i < count; ++i) {
    CaptureDeviceInfo info;
    wchar_t* name = nullptr;
    UINT32 len = 0;
    if (SUCCEEDED(activates[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name,
                                                   &len))) {
      info.friendly_name.assign(name, len);
      CoTaskMemFree(name);
    }
    wchar_t* link = nullptr;
    len = 0;
    if (SUCCEEDED(activates[i]->GetAllocatedString(
            MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &link, &len))) {
      info.symbolic_link.assign(link, len);
      CoTaskMemFree(link);
    }
    out.push_back(info);
    activates[i]->Release();
  }
  CoTaskMemFree(activates);
  return out;
}

bool MfCapture::openDevice(const CaptureDeviceInfo& device, int preferred_width,
                           int preferred_height, std::string* error) {
  ensureRuntime();
  close();
  if (device.symbolic_link.empty()) {
    if (error) *error = "设备符号链接为空";
    return false;
  }

  ComPtr<IMFAttributes> attrs;
  HRESULT hr = MFCreateAttributes(&attrs, 2);
  if (FAILED(hr)) {
    if (error) *error = "创建属性失败: " + hrText(hr);
    return false;
  }
  attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                 MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
  attrs->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                   device.symbolic_link.c_str());

  ComPtr<IMFMediaSource> source;
  hr = MFCreateDeviceSource(attrs.Get(), &source);
  if (FAILED(hr)) {
    // 常见原因：设备被占用、无权限或已移除。
    if (error) *error = "打开摄像头失败（可能被占用或无权限）: " + hrText(hr);
    return false;
  }

  ComPtr<IMFAttributes> reader_attrs;
  hr = MFCreateAttributes(&reader_attrs, 1);
  if (FAILED(hr)) {
    if (error) *error = "创建读取器属性失败: " + hrText(hr);
    return false;
  }
  reader_attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);

  ComPtr<IMFSourceReader> reader;
  hr = MFCreateSourceReaderFromMediaSource(source.Get(), reader_attrs.Get(), &reader);
  if (FAILED(hr)) {
    if (error) *error = "创建源读取器失败: " + hrText(hr);
    return false;
  }
  if (!openWithReader(reader.Get(), preferred_width, preferred_height, error)) return false;
  // 保留媒体源引用，避免 ComPtr 析构后源被释放。
  source_ = source.Detach();
  return true;
}

bool MfCapture::openFile(const std::wstring& path, std::string* error) {
  ensureRuntime();
  close();

  ComPtr<IMFAttributes> reader_attrs;
  HRESULT hr = MFCreateAttributes(&reader_attrs, 1);
  if (FAILED(hr)) {
    if (error) *error = "创建读取器属性失败: " + hrText(hr);
    return false;
  }
  reader_attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);

  ComPtr<IMFSourceReader> reader;
  hr = MFCreateSourceReaderFromURL(path.c_str(), reader_attrs.Get(), &reader);
  if (FAILED(hr)) {
    if (error) *error = "打开视频文件失败: " + hrText(hr);
    return false;
  }
  return openWithReader(reader.Get(), 0, 0, error);
}

bool MfCapture::openWithReader(void* source_reader, int preferred_width, int preferred_height,
                               std::string* error) {
  auto* reader = static_cast<IMFSourceReader*>(source_reader);
  const DWORD stream = MF_SOURCE_READER_FIRST_VIDEO_STREAM;

  // 选择最接近目标分辨率的原生类型。
  ComPtr<IMFMediaType> best;
  int best_score = 0x7fffffff;
  for (DWORD i = 0;; ++i) {
    ComPtr<IMFMediaType> type;
    if (FAILED(reader->GetNativeMediaType(stream, i, &type))) break;
    UINT32 w = 0;
    UINT32 h = 0;
    if (FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h))) continue;
    if (w == 0 || h == 0) continue;
    int score = 0;
    if (preferred_width > 0 && preferred_height > 0) {
      score = std::abs(static_cast<int>(w) - preferred_width) +
              std::abs(static_cast<int>(h) - preferred_height);
    }
    if (score < best_score) {
      best_score = score;
      best = type;
    }
  }
  if (!best) {
    if (error) *error = "没有可用的视频媒体类型";
    return false;
  }
  HRESULT hr = reader->SetCurrentMediaType(stream, nullptr, best.Get());
  if (FAILED(hr)) {
    if (error) *error = "设置原生媒体类型失败: " + hrText(hr);
    return false;
  }

  // 源帧率（用于离线导出时按原速写时间戳）。
  UINT32 rate_num = 0;
  UINT32 rate_den = 1;
  if (SUCCEEDED(MFGetAttributeRatio(best.Get(), MF_MT_FRAME_RATE, &rate_num, &rate_den)) &&
      rate_den > 0 && rate_num > 0) {
    fps_ = static_cast<double>(rate_num) / static_cast<double>(rate_den);
  }

  // 源时长（仅文件源有值）。
  {
    PROPVARIANT prop = {};
    if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION,
                                                   &prop))) {
      if (prop.vt == VT_UI8) {
        duration_100ns_ = static_cast<int64_t>(prop.uhVal.QuadPart);
      }
    }
    PropVariantClear(&prop);
  }

  // 输出统一转换为 RGB32（内存中为 BGRA），便于检测、合成与录制共用同一缓冲。
  ComPtr<IMFMediaType> out_type;
  hr = MFCreateMediaType(&out_type);
  if (FAILED(hr)) {
    if (error) *error = "创建输出媒体类型失败: " + hrText(hr);
    return false;
  }
  out_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  out_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
  hr = reader->SetCurrentMediaType(stream, nullptr, out_type.Get());
  if (FAILED(hr)) {
    if (error) *error = "无法转换为 RGB32（缺少色彩转换器）: " + hrText(hr);
    return false;
  }

  ComPtr<IMFMediaType> current;
  hr = reader->GetCurrentMediaType(stream, &current);
  if (FAILED(hr)) {
    if (error) *error = "读取当前媒体类型失败: " + hrText(hr);
    return false;
  }
  UINT32 w = 0;
  UINT32 h = 0;
  MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &w, &h);
  if (w == 0 || h == 0) {
    if (error) *error = "输出尺寸无效";
    return false;
  }

  // 保存读取器引用（调用方传入的是 ComPtr 的裸指针，这里必须 AddRef）。
  reader->AddRef();
  reader_ = reader;
  width_ = static_cast<int>(w);
  height_ = static_cast<int>(h);
  open_ = true;
  last_error_.clear();
  return true;
}

void MfCapture::close() {
  if (reader_) {
    static_cast<IMFSourceReader*>(reader_)->Release();
    reader_ = nullptr;
  }
  if (source_) {
    static_cast<IMFMediaSource*>(source_)->Release();
    source_ = nullptr;
  }
  open_ = false;
  width_ = 0;
  height_ = 0;
  fps_ = 0.0;
  duration_100ns_ = 0;
}

MfCapture::ReadResult MfCapture::readFrame(VideoFrame& out) {
  if (!reader_) return ReadResult::Error;
  auto* reader = static_cast<IMFSourceReader*>(reader_);

  DWORD flags = 0;
  LONGLONG timestamp = 0;
  ComPtr<IMFSample> sample;
  HRESULT hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags,
                                  &timestamp, &sample);
  if (FAILED(hr)) {
    // 设备移除、连接中断等都会表现为读取失败；具体原因由设备枚举轮询与重开逻辑处理。
    last_error_ = "读取帧失败（设备可能已移除或被占用）: " + hrText(hr);
    return ReadResult::DeviceRemoved;
  }
  if (flags & MF_SOURCE_READERF_ENDOFSTREAM) return ReadResult::EndOfStream;
  if (!sample) return ReadResult::NoSample;

  ComPtr<IMFMediaBuffer> buffer;
  hr = sample->ConvertToContiguousBuffer(&buffer);
  if (FAILED(hr)) {
    last_error_ = "获取帧缓冲失败: " + hrText(hr);
    return ReadResult::Error;
  }

  const int row_bytes = width_ * 4;
  out.width = width_;
  out.height = height_;
  out.stride = row_bytes;
  out.timestamp_100ns = timestamp;
  out.bgra.resize(static_cast<size_t>(row_bytes) * static_cast<size_t>(height_));

  ComPtr<IMF2DBuffer> buffer2d;
  BYTE* data = nullptr;
  LONG pitch = 0;
  if (SUCCEEDED(buffer.As(&buffer2d)) && SUCCEEDED(buffer2d->Lock2D(&data, &pitch))) {
    for (int y = 0; y < height_; ++y) {
      const BYTE* src_row = data + static_cast<ptrdiff_t>(y) * pitch;
      std::memcpy(out.bgra.data() + static_cast<size_t>(y) * static_cast<size_t>(row_bytes),
                  src_row, static_cast<size_t>(row_bytes));
    }
    buffer2d->Unlock2D();
    return ReadResult::Ok;
  }

  DWORD length = 0;
  hr = buffer->Lock(&data, nullptr, &length);
  if (FAILED(hr) || !data) {
    last_error_ = "锁定帧缓冲失败: " + hrText(hr);
    return ReadResult::Error;
  }
  const size_t need = static_cast<size_t>(row_bytes) * static_cast<size_t>(height_);
  if (length >= need) {
    std::memcpy(out.bgra.data(), data, need);
  } else {
    // 缓冲不足时按实际行跨度拷贝，避免越界。
    const size_t src_stride = length / static_cast<size_t>(height_);
    for (int y = 0; y < height_; ++y) {
      const size_t copy_bytes = std::min(static_cast<size_t>(row_bytes), src_stride);
      std::memcpy(out.bgra.data() + static_cast<size_t>(y) * static_cast<size_t>(row_bytes),
                  data + static_cast<size_t>(y) * src_stride, copy_bytes);
    }
  }
  buffer->Unlock();
  return ReadResult::Ok;
}

}  // namespace camera_mask_win
