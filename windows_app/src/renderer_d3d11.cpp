#include "renderer_d3d11.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace camera_mask_win {
namespace {

const char* kVertexShader = R"(
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut VS(uint vid : SV_VertexID) {
  VSOut o;
  float2 p = float2((vid << 1) & 2, vid & 2);
  o.pos = float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
  o.uv = p;
  return o;
}
)";

const char* kPixelShader = R"(
Texture2D tex : register(t0);
SamplerState samp : register(s0);
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
float4 PS(VSOut i) : SV_Target { return tex.Sample(samp, i.uv); }
)";

std::string hrText(HRESULT hr) {
  char buf[32];
  snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
  return buf;
}

}  // namespace

struct D3dRenderer::Impl {
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ComPtr<IDXGISwapChain> swapchain;
  ComPtr<ID3D11RenderTargetView> rtv;
  ComPtr<ID3D11Texture2D> texture;
  ComPtr<ID3D11ShaderResourceView> srv;
  ComPtr<ID3D11SamplerState> sampler;
  ComPtr<ID3D11VertexShader> vs;
  ComPtr<ID3D11PixelShader> ps;
  int tex_width = 0;
  int tex_height = 0;

  bool createShaders(std::string* error) {
    ComPtr<ID3DBlob> vs_blob;
    ComPtr<ID3DBlob> err_blob;
    HRESULT hr = D3DCompile(kVertexShader, strlen(kVertexShader), nullptr, nullptr, nullptr, "VS",
                            "vs_4_0", 0, 0, &vs_blob, &err_blob);
    if (FAILED(hr)) {
      if (error) *error = "编译顶点着色器失败: " + hrText(hr);
      return false;
    }
    hr = device->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr,
                                    &vs);
    if (FAILED(hr)) {
      if (error) *error = "创建顶点着色器失败: " + hrText(hr);
      return false;
    }
    ComPtr<ID3DBlob> ps_blob;
    hr = D3DCompile(kPixelShader, strlen(kPixelShader), nullptr, nullptr, nullptr, "PS", "ps_4_0",
                    0, 0, &ps_blob, &err_blob);
    if (FAILED(hr)) {
      if (error) *error = "编译像素着色器失败: " + hrText(hr);
      return false;
    }
    hr = device->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(), nullptr,
                                   &ps);
    if (FAILED(hr)) {
      if (error) *error = "创建像素着色器失败: " + hrText(hr);
      return false;
    }
    return true;
  }

  bool createSampler() {
    D3D11_SAMPLER_DESC desc = {};
    desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.MaxLOD = D3D11_FLOAT32_MAX;
    return SUCCEEDED(device->CreateSamplerState(&desc, &sampler));
  }

  bool createTarget(std::string* error) {
    ComPtr<ID3D11Texture2D> back;
    HRESULT hr = swapchain->GetBuffer(0, IID_PPV_ARGS(&back));
    if (FAILED(hr)) {
      if (error) *error = "获取后台缓冲失败: " + hrText(hr);
      return false;
    }
    hr = device->CreateRenderTargetView(back.Get(), nullptr, &rtv);
    if (FAILED(hr)) {
      if (error) *error = "创建渲染目标失败: " + hrText(hr);
      return false;
    }
    return true;
  }

  bool ensureTexture(int width, int height, std::string* error) {
    if (texture && tex_width == width && tex_height == height) return true;
    srv.Reset();
    texture.Reset();
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    HRESULT hr = device->CreateTexture2D(&desc, nullptr, &texture);
    if (FAILED(hr)) {
      if (error) *error = "创建帧纹理失败: " + hrText(hr);
      return false;
    }
    hr = device->CreateShaderResourceView(texture.Get(), nullptr, &srv);
    if (FAILED(hr)) {
      if (error) *error = "创建纹理视图失败: " + hrText(hr);
      return false;
    }
    tex_width = width;
    tex_height = height;
    return true;
  }
};

D3dRenderer::D3dRenderer() : impl_(new Impl()) {}

D3dRenderer::~D3dRenderer() {
  shutdown();
  delete impl_;
  impl_ = nullptr;
}

bool D3dRenderer::init(HWND hwnd, int width, int height, std::string* error) {
  shutdown();
  hwnd_ = hwnd;
  width_ = std::max(1, width);
  height_ = std::max(1, height);

  DXGI_SWAP_CHAIN_DESC scd = {};
  scd.BufferDesc.Width = static_cast<UINT>(width_);
  scd.BufferDesc.Height = static_cast<UINT>(height_);
  scd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  scd.BufferDesc.RefreshRate.Numerator = 0;
  scd.BufferDesc.RefreshRate.Denominator = 1;
  scd.SampleDesc.Count = 1;
  scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  scd.BufferCount = 2;
  scd.OutputWindow = hwnd;
  scd.Windowed = TRUE;
  scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

  const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                      D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
  D3D_FEATURE_LEVEL obtained = D3D_FEATURE_LEVEL_11_0;
  HRESULT hr = D3D11CreateDeviceAndSwapChain(
      nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
      &scd, &impl_->swapchain, &impl_->device, &obtained, &impl_->context);
  if (FAILED(hr)) {
    if (error) *error = "创建 D3D11 设备失败: " + hrText(hr);
    return false;
  }
  if (!impl_->createTarget(error)) return false;
  if (!impl_->createShaders(error)) return false;
  if (!impl_->createSampler()) {
    if (error) *error = "创建采样器失败";
    return false;
  }
  device_lost_ = false;
  return true;
}

ID3D11Device* D3dRenderer::device() const { return impl_ ? impl_->device.Get() : nullptr; }

ID3D11DeviceContext* D3dRenderer::context() const {
  return impl_ ? impl_->context.Get() : nullptr;
}

void D3dRenderer::shutdown() {
  if (!impl_) return;
  impl_->srv.Reset();
  impl_->texture.Reset();
  impl_->sampler.Reset();
  impl_->ps.Reset();
  impl_->vs.Reset();
  impl_->rtv.Reset();
  impl_->swapchain.Reset();
  impl_->context.Reset();
  impl_->device.Reset();
  impl_->tex_width = 0;
  impl_->tex_height = 0;
  hwnd_ = nullptr;
}

bool D3dRenderer::resize(int width, int height, std::string* error) {
  if (!impl_->swapchain) return false;
  width_ = std::max(1, width);
  height_ = std::max(1, height);
  impl_->rtv.Reset();
  HRESULT hr = impl_->swapchain->ResizeBuffers(0, static_cast<UINT>(width_),
                                              static_cast<UINT>(height_),
                                              DXGI_FORMAT_B8G8R8A8_UNORM, 0);
  if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
    device_lost_ = true;
    if (error) *error = "图形设备已丢失";
    return false;
  }
  if (FAILED(hr)) {
    if (error) *error = "调整交换链失败: " + hrText(hr);
    return false;
  }
  return impl_->createTarget(error);
}

bool D3dRenderer::recreate(std::string* error) {
  const HWND hwnd = hwnd_;
  const int w = width_;
  const int h = height_;
  shutdown();
  if (!hwnd) {
    if (error) *error = "窗口句柄无效";
    return false;
  }
  return init(hwnd, w, h, error);
}

bool D3dRenderer::present(const uint8_t* bgra, int width, int height, int stride,
                          std::string* error) {
  if (!impl_->device || !bgra || width <= 0 || height <= 0 || stride < width * 4) {
    if (error) *error = "呈现参数无效";
    return false;
  }
  if (device_lost_) {
    if (error) *error = "图形设备已丢失";
    return false;
  }
  if (!impl_->ensureTexture(width, height, error)) return false;

  D3D11_MAPPED_SUBRESOURCE mapped = {};
  HRESULT hr = impl_->context->Map(impl_->texture.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
  if (FAILED(hr)) {
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) device_lost_ = true;
    if (error) *error = "映射纹理失败: " + hrText(hr);
    return false;
  }
  for (int y = 0; y < height; ++y) {
    std::memcpy(static_cast<uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
                bgra + static_cast<size_t>(y) * static_cast<size_t>(stride),
                static_cast<size_t>(width) * 4u);
  }
  impl_->context->Unmap(impl_->texture.Get(), 0);

  // 目标区域：按视频比例居中（letterbox）。
  const float scale = std::min(static_cast<float>(width_) / static_cast<float>(width),
                               static_cast<float>(height_) / static_cast<float>(height));
  const float vw = static_cast<float>(width) * scale;
  const float vh = static_cast<float>(height) * scale;
  D3D11_VIEWPORT vp = {};
  vp.TopLeftX = (static_cast<float>(width_) - vw) * 0.5f;
  vp.TopLeftY = (static_cast<float>(height_) - vh) * 0.5f;
  vp.Width = vw;
  vp.Height = vh;
  vp.MinDepth = 0.f;
  vp.MaxDepth = 1.f;

  impl_->context->OMSetRenderTargets(1, impl_->rtv.GetAddressOf(), nullptr);
  D3D11_VIEWPORT full = {};
  full.Width = static_cast<float>(width_);
  full.Height = static_cast<float>(height_);
  full.MaxDepth = 1.f;
  impl_->context->RSSetViewports(1, &full);
  const float clear[4] = {0.f, 0.f, 0.f, 1.f};
  impl_->context->ClearRenderTargetView(impl_->rtv.Get(), clear);
  impl_->context->RSSetViewports(1, &vp);

  impl_->context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
  impl_->context->VSSetShader(impl_->vs.Get(), nullptr, 0);
  impl_->context->PSSetShader(impl_->ps.Get(), nullptr, 0);
  ID3D11ShaderResourceView* srv = impl_->srv.Get();
  impl_->context->PSSetShaderResources(0, 1, &srv);
  ID3D11SamplerState* sampler = impl_->sampler.Get();
  impl_->context->PSSetSamplers(0, 1, &sampler);
  impl_->context->Draw(4, 0);

  hr = impl_->swapchain->Present(1, 0);
  if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
    device_lost_ = true;
    if (error) *error = "图形设备已丢失";
    return false;
  }
  if (FAILED(hr)) {
    if (error) *error = "呈现失败: " + hrText(hr);
    return false;
  }
  return true;
}

}  // namespace camera_mask_win
