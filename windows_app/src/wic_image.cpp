#include "wic_image.h"

#include <windows.h>
#include <wincodec.h>

#include <cstdio>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace camera_mask_win {
namespace {

void ensureCom() {
  const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (hr == RPC_E_CHANGED_MODE) {
    // 已有线程模型，忽略。
  }
}

std::string hrToString(HRESULT hr) {
  char buf[32];
  snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
  return buf;
}

}  // namespace

bool loadImageBgr(const std::wstring& path, Image& out, std::string* error) {
  ensureCom();
  ComPtr<IWICImagingFactory> factory;
  HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory));
  if (FAILED(hr)) {
    if (error) *error = "创建 WIC 工厂失败: " + hrToString(hr);
    return false;
  }

  ComPtr<IWICBitmapDecoder> decoder;
  hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                          WICDecodeMetadataCacheOnLoad, &decoder);
  if (FAILED(hr)) {
    if (error) *error = "无法解码图像: " + hrToString(hr);
    return false;
  }

  ComPtr<IWICBitmapFrameDecode> frame;
  hr = decoder->GetFrame(0, &frame);
  if (FAILED(hr)) {
    if (error) *error = "读取图像帧失败: " + hrToString(hr);
    return false;
  }

  UINT w = 0;
  UINT h = 0;
  hr = frame->GetSize(&w, &h);
  if (FAILED(hr) || w == 0 || h == 0) {
    if (error) *error = "图像尺寸无效";
    return false;
  }

  ComPtr<IWICFormatConverter> conv;
  hr = factory->CreateFormatConverter(&conv);
  if (FAILED(hr)) {
    if (error) *error = "创建格式转换器失败: " + hrToString(hr);
    return false;
  }
  hr = conv->Initialize(frame.Get(), GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr,
                        0.f, WICBitmapPaletteTypeCustom);
  if (FAILED(hr)) {
    if (error) *error = "像素格式转换失败: " + hrToString(hr);
    return false;
  }

  out.width = static_cast<int>(w);
  out.height = static_cast<int>(h);
  out.bgr.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u);
  hr = conv->CopyPixels(nullptr, w * 3u, static_cast<UINT>(out.bgr.size()), out.bgr.data());
  if (FAILED(hr)) {
    if (error) *error = "复制像素失败: " + hrToString(hr);
    return false;
  }
  return true;
}

bool saveImageBgr(const std::wstring& path, const Image& img, std::string* error) {
  if (img.width <= 0 || img.height <= 0 ||
      img.bgr.size() < static_cast<size_t>(img.width) * static_cast<size_t>(img.height) * 3u) {
    if (error) *error = "图像数据无效";
    return false;
  }
  ensureCom();
  ComPtr<IWICImagingFactory> factory;
  HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory));
  if (FAILED(hr)) {
    if (error) *error = "创建 WIC 工厂失败: " + hrToString(hr);
    return false;
  }

  ComPtr<IWICStream> stream;
  hr = factory->CreateStream(&stream);
  if (FAILED(hr)) {
    if (error) *error = "创建流失败: " + hrToString(hr);
    return false;
  }
  hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
  if (FAILED(hr)) {
    if (error) *error = "无法写入文件: " + hrToString(hr);
    return false;
  }

  ComPtr<IWICBitmapEncoder> encoder;
  hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
  if (FAILED(hr)) {
    if (error) *error = "创建 PNG 编码器失败: " + hrToString(hr);
    return false;
  }
  hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
  if (FAILED(hr)) {
    if (error) *error = "初始化编码器失败: " + hrToString(hr);
    return false;
  }

  ComPtr<IWICBitmapFrameEncode> frame;
  hr = encoder->CreateNewFrame(&frame, nullptr);
  if (FAILED(hr)) {
    if (error) *error = "创建帧失败: " + hrToString(hr);
    return false;
  }
  hr = frame->Initialize(nullptr);
  if (FAILED(hr)) {
    if (error) *error = "初始化帧失败: " + hrToString(hr);
    return false;
  }
  hr = frame->SetSize(static_cast<UINT>(img.width), static_cast<UINT>(img.height));
  if (FAILED(hr)) {
    if (error) *error = "设置尺寸失败: " + hrToString(hr);
    return false;
  }
  WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
  hr = frame->SetPixelFormat(&fmt);
  if (FAILED(hr)) {
    if (error) *error = "设置像素格式失败: " + hrToString(hr);
    return false;
  }
  // WIC 的接口签名要求非 const 指针，但不会修改缓冲区。
  hr = frame->WritePixels(static_cast<UINT>(img.height), static_cast<UINT>(img.width) * 3u,
                          static_cast<UINT>(img.bgr.size()),
                          const_cast<uint8_t*>(img.bgr.data()));
  if (FAILED(hr)) {
    if (error) *error = "写入像素失败: " + hrToString(hr);
    return false;
  }
  hr = frame->Commit();
  if (FAILED(hr)) {
    if (error) *error = "提交帧失败: " + hrToString(hr);
    return false;
  }
  hr = encoder->Commit();
  if (FAILED(hr)) {
    if (error) *error = "提交编码失败: " + hrToString(hr);
    return false;
  }
  return true;
}

}  // namespace camera_mask_win
