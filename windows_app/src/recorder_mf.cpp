#include "recorder_mf.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace camera_mask_win {
namespace {

std::string hrText(HRESULT hr) {
  char buf[32];
  snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
  return buf;
}

}  // namespace

MfRecorder::MfRecorder() {}

MfRecorder::~MfRecorder() { stop(); }

bool MfRecorder::start(const std::wstring& path, int width, int height, int fps,
                       std::string* error) {
  stop();
  // H.264 编码器要求偶数尺寸。
  width_ = width - (width % 2);
  height_ = height - (height % 2);
  fps_ = fps > 0 ? fps : 30;
  frame_index_ = 0;
  if (width_ <= 0 || height_ <= 0) {
    if (error) *error = "录像尺寸无效";
    return false;
  }

  ComPtr<IMFSinkWriter> writer;
  HRESULT hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, nullptr, &writer);
  if (FAILED(hr)) {
    if (error) *error = "创建录像写入器失败: " + hrText(hr);
    return false;
  }

  // 输出：H.264
  ComPtr<IMFMediaType> out_type;
  hr = MFCreateMediaType(&out_type);
  if (FAILED(hr)) {
    if (error) *error = "创建输出类型失败: " + hrText(hr);
    return false;
  }
  out_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  out_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
  out_type->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(width_ * height_ * 8));
  MFSetAttributeSize(out_type.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width_),
                     static_cast<UINT32>(height_));
  MFSetAttributeRatio(out_type.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps_), 1);
  MFSetAttributeRatio(out_type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
  out_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);

  DWORD stream_index = 0;
  hr = writer->AddStream(out_type.Get(), &stream_index);
  if (FAILED(hr)) {
    if (error) *error = "添加视频流失败: " + hrText(hr);
    return false;
  }

  // 输入：RGB32（内存中为 BGRA）
  ComPtr<IMFMediaType> in_type;
  hr = MFCreateMediaType(&in_type);
  if (FAILED(hr)) {
    if (error) *error = "创建输入类型失败: " + hrText(hr);
    return false;
  }
  in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  in_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
  MFSetAttributeSize(in_type.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width_),
                     static_cast<UINT32>(height_));
  MFSetAttributeRatio(in_type.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps_), 1);
  MFSetAttributeRatio(in_type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
  in_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
  // RGB32 的默认跨度为负（自下而上）；我们提供的是自上而下的行序，必须显式声明正跨度，
  // 否则编码器会把画面上下颠倒。
  in_type->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(width_) * 4u);

  hr = writer->SetInputMediaType(stream_index, in_type.Get(), nullptr);
  if (FAILED(hr)) {
    if (error) *error = "设置输入类型失败（可能缺少色彩转换器）: " + hrText(hr);
    return false;
  }

  hr = writer->BeginWriting();
  if (FAILED(hr)) {
    if (error) *error = "开始写入失败: " + hrText(hr);
    return false;
  }

  writer->AddRef();
  writer_ = writer.Get();
  stream_index_ = stream_index;
  recording_ = true;
  last_error_.clear();
  return true;
}

bool MfRecorder::writeFrame(const uint8_t* bgra, int width, int height, int stride,
                            std::string* error) {
  if (!recording_ || !writer_) {
    if (error) *error = "未在录像";
    return false;
  }
  if (!bgra || width < width_ || height < height_ || stride < width * 4) {
    if (error) *error = "帧参数与录像尺寸不匹配";
    return false;
  }

  const DWORD row_bytes = static_cast<DWORD>(width_) * 4u;
  const DWORD total = row_bytes * static_cast<DWORD>(height_);

  ComPtr<IMFMediaBuffer> buffer;
  HRESULT hr = MFCreateMemoryBuffer(total, &buffer);
  if (FAILED(hr)) {
    if (error) *error = "创建帧缓冲失败: " + hrText(hr);
    return false;
  }
  BYTE* dst = nullptr;
  hr = buffer->Lock(&dst, nullptr, nullptr);
  if (FAILED(hr) || !dst) {
    if (error) *error = "锁定帧缓冲失败: " + hrText(hr);
    return false;
  }
  for (int y = 0; y < height_; ++y) {
    std::memcpy(dst + static_cast<size_t>(y) * row_bytes,
                bgra + static_cast<size_t>(y) * static_cast<size_t>(stride), row_bytes);
  }
  buffer->Unlock();
  buffer->SetCurrentLength(total);

  ComPtr<IMFSample> sample;
  hr = MFCreateSample(&sample);
  if (FAILED(hr)) {
    if (error) *error = "创建样本失败: " + hrText(hr);
    return false;
  }
  sample->AddBuffer(buffer.Get());
  const LONGLONG duration = 10000000LL / fps_;
  sample->SetSampleTime(frame_index_ * duration);
  sample->SetSampleDuration(duration);

  auto* writer = static_cast<IMFSinkWriter*>(writer_);
  hr = writer->WriteSample(stream_index_, sample.Get());
  if (FAILED(hr)) {
    last_error_ = "写入帧失败: " + hrText(hr);
    if (error) *error = last_error_;
    return false;
  }
  frame_index_ += 1;
  return true;
}

void MfRecorder::stop() {
  if (writer_) {
    auto* writer = static_cast<IMFSinkWriter*>(writer_);
    if (recording_) writer->Finalize();
    writer->Release();
    writer_ = nullptr;
  }
  recording_ = false;
  stream_index_ = 0;
  frame_index_ = 0;
}

}  // namespace camera_mask_win
