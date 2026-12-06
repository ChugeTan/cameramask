#include "gpu_mask.h"

#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace camera_mask_win {
namespace {

// ---- HLSL ----

const char* kQuadVS = R"(
cbuffer QuadCB : register(b0) { float2 g_frame_size; float2 g_pad; };
struct VSIn {
  float2 pos : POSITION;
  float2 uv : TEXCOORD0;
  float4 misc : TEXCOORD1;
  float4 rect : TEXCOORD2;
};
struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float4 misc : TEXCOORD1;
  float4 rect : TEXCOORD2;
};
VSOut VS(VSIn i) {
  VSOut o;
  float2 ndc = float2(i.pos.x / g_frame_size.x * 2.0 - 1.0, 1.0 - i.pos.y / g_frame_size.y * 2.0);
  o.pos = float4(ndc, 0.0, 1.0);
  o.uv = i.uv;
  o.misc = i.misc;
  o.rect = i.rect;
  return o;
}
)";

const char* kBlockPS = R"(
cbuffer BlockCB : register(b0) {
  float2 g_frame_size;
  float2 g_noise_size;
  float g_subuv;
  float g_thr;
  float g_exponent;
  float g_max_alpha;
  float3 g_block_color;
  float g_pad;
};
Texture2D<float> g_noise : register(t0);
SamplerState g_nearest : register(s0);
struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float4 misc : TEXCOORD1;
  float4 rect : TEXCOORD2;
};
float4 PS(VSOut i) : SV_Target {
  // 与 CPU 参考实现一致：用整数像素索引映射 subUV 单元（避免像素中心插值在单元边界取到相邻像素）。
  int frame = int(i.misc.x + 0.5);
  int subuv = max(1, int(g_subuv + 0.5));
  int cw = max(1, int(g_noise_size.x) / subuv);
  int ch = max(1, int(g_noise_size.y) / subuv);
  int fx = frame % subuv;
  int fy = frame / subuv;
  int qx = int(floor(i.pos.x)) - int(i.rect.x + 0.5);
  int qy = int(floor(i.pos.y)) - int(i.rect.y + 0.5);
  int qw = max(1, int(i.rect.z + 0.5));
  int qh = max(1, int(i.rect.w + 0.5));
  int cx = min(cw - 1, (qx * cw) / qw);
  int cy = min(ch - 1, (qy * ch) / qh);
  int x0 = fx * cw;
  int y0 = fy * ch;
  if (x0 + cx >= int(g_noise_size.x) || y0 + cy >= int(g_noise_size.y)) { x0 = 0; y0 = 0; }
  float px = (float(x0 + cx) + 0.5) / g_noise_size.x;
  float py = (float(y0 + cy) + 0.5) / g_noise_size.y;
  float v = g_noise.SampleLevel(g_nearest, float2(px, py), 0.0);
  float a = saturate((v - g_thr) / max(1e-6, 1.0 - g_thr));
  a = pow(a, g_exponent);
  float k = saturate(a * g_max_alpha);
  return float4(g_block_color, k);
}
)";

const char* kDispPS = R"(
cbuffer DispCB : register(b0) { float2 g_frame_size; float2 g_strength; float4 g_pad; };
Texture2D<float2> g_fields : register(t0);
SamplerState g_linear : register(s0);
struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float4 misc : TEXCOORD1;
  float4 rect : TEXCOORD2;
};
float4 PS(VSOut i) : SV_Target {
  float2 uv = i.pos.xy / g_frame_size;
  float2 f = g_fields.SampleLevel(g_linear, uv, 0.0);
  float alpha = i.misc.z;
  float seed = i.misc.w;
  float dx = ((f.x - 0.5) * 2.0 + seed) * (g_strength.x * alpha);
  float dy = ((f.y - 0.5) * 2.0 + seed * 0.5) * (g_strength.y * alpha);
  return float4(dx, dy, 0.0, alpha);
}
)";

const char* kFullVS = R"(
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut VS(uint vid : SV_VertexID) {
  VSOut o;
  float2 p = float2((vid << 1) & 2, vid & 2);
  o.pos = float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
  o.uv = p;
  return o;
}
)";

const char* kFinalPS = R"(
cbuffer FinalCB : register(b0) {
  float2 g_frame_size;
  float3 g_tint;
  float g_tint_strength;
  float g_use_tint;
  float4 g_pad;
  float g_pad2;
};
Texture2D<float4> g_src : register(t0);
Texture2D<float4> g_disp : register(t1);
Texture2D<float2> g_fields : register(t2);
SamplerState g_linear : register(s0);
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

int2 reflectCoord(int2 p, int2 size) {
  for (int k = 0; k < 8; ++k) {
    if (p.x < 0) p.x = -p.x - 1;
    if (p.x >= size.x) p.x = 2 * size.x - 1 - p.x;
    if (p.y < 0) p.y = -p.y - 1;
    if (p.y >= size.y) p.y = 2 * size.y - 1 - p.y;
  }
  return clamp(p, int2(0, 0), size - 1);
}

float4 PS(VSOut i) : SV_Target {
  int2 size = int2(g_frame_size);
  int2 pix = int2(floor(i.pos.xy));
  float4 d = g_disp.SampleLevel(g_linear, i.pos.xy / g_frame_size, 0.0);
  float2 src = float2(pix) + d.xy;
  int2 base = int2(floor(src));
  float2 frac = src - float2(base);
  int2 p00 = reflectCoord(base, size);
  int2 p10 = reflectCoord(base + int2(1, 0), size);
  int2 p01 = reflectCoord(base + int2(0, 1), size);
  int2 p11 = reflectCoord(base + int2(1, 1), size);
  float4 c00 = g_src.Load(int3(p00, 0));
  float4 c10 = g_src.Load(int3(p10, 0));
  float4 c01 = g_src.Load(int3(p01, 0));
  float4 c11 = g_src.Load(int3(p11, 0));
  float4 color = lerp(lerp(c00, c10, frac.x), lerp(c01, c11, frac.x), frac.y);
  if (g_use_tint > 0.5) {
    float2 f = g_fields.SampleLevel(g_linear, i.pos.xy / g_frame_size, 0.0);
    float mask = saturate((f.x - 0.35) / 0.35);
    float t = saturate(d.a * mask * g_tint_strength * 0.85);
    color.rgb = lerp(color.rgb, g_tint, t);
  }
  return float4(color.rgb, 1.0);
}
)";

struct QuadVertex {
  float x, y;      // 像素坐标
  float u, v;      // 四边形内 UV
  float frame;     // 发射器 0：subUV 帧号
  float emitter;   // 0 / 1
  float alpha;     // 发射器 1：揭示 alpha
  float seed;      // 发射器 1：位移种子
  float rx, ry;    // 四边形左上角
  float rw, rh;    // 四边形尺寸
};

struct QuadCB {
  float frame_size[2];
  float pad[2];
};

struct BlockCB {
  float frame_size[2];
  float noise_size[2];
  float subuv;
  float thr;
  float exponent;
  float max_alpha;
  float block_color[3];
  float pad;
};

struct DispCB {
  float frame_size[2];
  float strength[2];
  float pad[4];
};

struct FinalCB {
  float frame_size[2];
  float tint[3];
  float tint_strength;
  float use_tint;
  float pad[4];
  float pad2;
};

std::string hrText(HRESULT hr) {
  char buf[32];
  snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
  return buf;
}

}  // namespace

struct GpuMaskRenderer::Impl {
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;

  ComPtr<ID3D11VertexShader> quad_vs;
  ComPtr<ID3D11VertexShader> full_vs;
  ComPtr<ID3D11PixelShader> block_ps;
  ComPtr<ID3D11PixelShader> disp_ps;
  ComPtr<ID3D11PixelShader> final_ps;
  ComPtr<ID3D11InputLayout> quad_layout;

  ComPtr<ID3D11BlendState> block_blend;
  ComPtr<ID3D11BlendState> disp_blend;
  ComPtr<ID3D11RasterizerState> raster;
  ComPtr<ID3D11SamplerState> nearest_sampler;
  ComPtr<ID3D11SamplerState> linear_sampler;

  ComPtr<ID3D11Buffer> cb_quad;
  ComPtr<ID3D11Buffer> cb_block;
  ComPtr<ID3D11Buffer> cb_disp;
  ComPtr<ID3D11Buffer> cb_final;

  ComPtr<ID3D11Buffer> vb_block;
  ComPtr<ID3D11Buffer> vb_disp;
  size_t vb_block_quads = 0;
  size_t vb_disp_quads = 0;

  ComPtr<ID3D11Texture2D> src_tex;
  ComPtr<ID3D11Texture2D> block_tex;
  ComPtr<ID3D11RenderTargetView> block_rtv;
  ComPtr<ID3D11ShaderResourceView> block_srv;
  ComPtr<ID3D11Texture2D> disp_tex;
  ComPtr<ID3D11RenderTargetView> disp_rtv;
  ComPtr<ID3D11ShaderResourceView> disp_srv;
  ComPtr<ID3D11Texture2D> final_tex;
  ComPtr<ID3D11RenderTargetView> final_rtv;
  ComPtr<ID3D11Texture2D> staging;

  ComPtr<ID3D11Texture2D> noise_tex;
  ComPtr<ID3D11ShaderResourceView> noise_srv;
  ComPtr<ID3D11Texture2D> fields_tex;
  ComPtr<ID3D11ShaderResourceView> fields_srv;

  int width = 0;
  int height = 0;
  int noise_w = 0;
  int noise_h = 0;
  int fields_w = 0;
  int fields_h = 0;
  float fields_tile = -1.f;
  std::vector<float> fx;
  std::vector<float> fy;

  bool ensureTargets(int w, int h, std::string* error);
  bool ensureNoise(const camera_mask::NoiseTexture& noise, std::string* error);
  bool ensureFields(const camera_mask::NoiseTexture& noise, int w, int h, float tile,
                    std::string* error);
  bool ensureQuadBuffer(ComPtr<ID3D11Buffer>& vb, size_t& capacity, size_t needed,
                        std::string* error);
};

GpuMaskRenderer::GpuMaskRenderer() : impl_(new Impl()) {}

GpuMaskRenderer::~GpuMaskRenderer() {
  shutdown();
  delete impl_;
  impl_ = nullptr;
}

void GpuMaskRenderer::shutdown() {
  if (!impl_) return;
  impl_->device.Reset();
  impl_->context.Reset();
  ready_ = false;
}

bool GpuMaskRenderer::init(ID3D11Device* device, ID3D11DeviceContext* context,
                           std::string* error) {
  if (!device || !context) {
    if (error) *error = "D3D11 设备无效";
    return false;
  }
  impl_->device = device;
  impl_->context = context;

  auto compile = [&](const char* src, const char* entry, const char* profile,
                     ComPtr<ID3DBlob>& blob) {
    ComPtr<ID3DBlob> err_blob;
    const HRESULT hr = D3DCompile(src, strlen(src), nullptr, nullptr, nullptr, entry, profile, 0,
                                  0, &blob, &err_blob);
    if (FAILED(hr)) {
      if (error) *error = std::string("编译着色器失败(") + entry + "): " + hrText(hr);
      return false;
    }
    return true;
  };

  ComPtr<ID3DBlob> blob;
  if (!compile(kQuadVS, "VS", "vs_4_0", blob)) return false;
  if (FAILED(impl_->device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(),
                                               nullptr, &impl_->quad_vs))) {
    if (error) *error = "创建四边形顶点着色器失败";
    return false;
  }
  const D3D11_INPUT_ELEMENT_DESC layout[] = {
      {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
  };
  if (FAILED(impl_->device->CreateInputLayout(layout, 4, blob->GetBufferPointer(),
                                              blob->GetBufferSize(), &impl_->quad_layout))) {
    if (error) *error = "创建输入布局失败";
    return false;
  }

  if (!compile(kFullVS, "VS", "vs_4_0", blob)) return false;
  if (FAILED(impl_->device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(),
                                               nullptr, &impl_->full_vs))) {
    if (error) *error = "创建全屏顶点着色器失败";
    return false;
  }

  if (!compile(kBlockPS, "PS", "ps_4_0", blob)) return false;
  if (FAILED(impl_->device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(),
                                              nullptr, &impl_->block_ps))) {
    if (error) *error = "创建块状压暗着色器失败";
    return false;
  }
  if (!compile(kDispPS, "PS", "ps_4_0", blob)) return false;
  if (FAILED(impl_->device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(),
                                              nullptr, &impl_->disp_ps))) {
    if (error) *error = "创建位移场着色器失败";
    return false;
  }
  if (!compile(kFinalPS, "PS", "ps_4_0", blob)) return false;
  if (FAILED(impl_->device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(),
                                              nullptr, &impl_->final_ps))) {
    if (error) *error = "创建合成着色器失败";
    return false;
  }

  // 混合状态：块状压暗用 alpha 混合；位移场 RGB 覆盖、alpha 取最大值。
  D3D11_BLEND_DESC bd = {};
  bd.RenderTarget[0].BlendEnable = TRUE;
  bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
  bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
  bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
  bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
  bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
  bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
  if (FAILED(impl_->device->CreateBlendState(&bd, &impl_->block_blend))) {
    if (error) *error = "创建块状混合状态失败";
    return false;
  }
  D3D11_BLEND_DESC dd = {};
  dd.RenderTarget[0].BlendEnable = TRUE;
  dd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
  dd.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
  dd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
  dd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
  dd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
  dd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_MAX;
  if (FAILED(impl_->device->CreateBlendState(&dd, &impl_->disp_blend))) {
    if (error) *error = "创建位移混合状态失败";
    return false;
  }

  D3D11_RASTERIZER_DESC rd = {};
  rd.FillMode = D3D11_FILL_SOLID;
  rd.CullMode = D3D11_CULL_NONE;
  rd.DepthClipEnable = TRUE;
  if (FAILED(impl_->device->CreateRasterizerState(&rd, &impl_->raster))) {
    if (error) *error = "创建光栅状态失败";
    return false;
  }

  D3D11_SAMPLER_DESC sd = {};
  sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
  sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
  sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
  sd.MaxLOD = D3D11_FLOAT32_MAX;
  sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
  if (FAILED(impl_->device->CreateSamplerState(&sd, &impl_->nearest_sampler))) {
    if (error) *error = "创建最近邻采样器失败";
    return false;
  }
  sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
  if (FAILED(impl_->device->CreateSamplerState(&sd, &impl_->linear_sampler))) {
    if (error) *error = "创建线性采样器失败";
    return false;
  }

  auto makeCb = [&](UINT size, ComPtr<ID3D11Buffer>& out) {
    D3D11_BUFFER_DESC desc = {};
    desc.ByteWidth = size;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    return SUCCEEDED(impl_->device->CreateBuffer(&desc, nullptr, &out));
  };
  if (!makeCb(sizeof(QuadCB), impl_->cb_quad) || !makeCb(sizeof(BlockCB), impl_->cb_block) ||
      !makeCb(sizeof(DispCB), impl_->cb_disp) || !makeCb(sizeof(FinalCB), impl_->cb_final)) {
    if (error) *error = "创建常量缓冲失败";
    return false;
  }

  ready_ = true;
  return true;
}

bool GpuMaskRenderer::Impl::ensureTargets(int w, int h, std::string* error) {
  if (w == width && h == height && src_tex && final_tex && staging) return true;
  width = w;
  height = h;
  src_tex.Reset();
  block_tex.Reset();
  block_rtv.Reset();
  block_srv.Reset();
  disp_tex.Reset();
  disp_rtv.Reset();
  disp_srv.Reset();
  final_tex.Reset();
  final_rtv.Reset();
  staging.Reset();

  D3D11_TEXTURE2D_DESC desc = {};
  desc.Width = static_cast<UINT>(w);
  desc.Height = static_cast<UINT>(h);
  desc.MipLevels = 1;
  desc.ArraySize = 1;
  desc.SampleDesc.Count = 1;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.Usage = D3D11_USAGE_DYNAMIC;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  if (FAILED(device->CreateTexture2D(&desc, nullptr, &src_tex))) {
    if (error) *error = "创建源纹理失败";
    return false;
  }

  desc.Usage = D3D11_USAGE_DEFAULT;
  desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  desc.CPUAccessFlags = 0;
  if (FAILED(device->CreateTexture2D(&desc, nullptr, &block_tex)) ||
      FAILED(device->CreateRenderTargetView(block_tex.Get(), nullptr, &block_rtv)) ||
      FAILED(device->CreateShaderResourceView(block_tex.Get(), nullptr, &block_srv))) {
    if (error) *error = "创建块状目标失败";
    return false;
  }
  if (FAILED(device->CreateTexture2D(&desc, nullptr, &final_tex)) ||
      FAILED(device->CreateRenderTargetView(final_tex.Get(), nullptr, &final_rtv))) {
    if (error) *error = "创建合成目标失败";
    return false;
  }

  desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
  if (FAILED(device->CreateTexture2D(&desc, nullptr, &disp_tex)) ||
      FAILED(device->CreateRenderTargetView(disp_tex.Get(), nullptr, &disp_rtv)) ||
      FAILED(device->CreateShaderResourceView(disp_tex.Get(), nullptr, &disp_srv))) {
    if (error) *error = "创建位移目标失败";
    return false;
  }

  D3D11_TEXTURE2D_DESC st = {};
  st.Width = static_cast<UINT>(w);
  st.Height = static_cast<UINT>(h);
  st.MipLevels = 1;
  st.ArraySize = 1;
  st.SampleDesc.Count = 1;
  st.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  st.Usage = D3D11_USAGE_STAGING;
  st.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  if (FAILED(device->CreateTexture2D(&st, nullptr, &staging))) {
    if (error) *error = "创建回读纹理失败";
    return false;
  }
  return true;
}

bool GpuMaskRenderer::Impl::ensureNoise(const camera_mask::NoiseTexture& noise,
                                        std::string* error) {
  if (!noise.valid()) {
    if (error) *error = "噪声纹理无效";
    return false;
  }
  if (noise_tex && noise_w == noise.width() && noise_h == noise.height()) return true;
  noise_srv.Reset();
  noise_tex.Reset();
  D3D11_TEXTURE2D_DESC desc = {};
  desc.Width = static_cast<UINT>(noise.width());
  desc.Height = static_cast<UINT>(noise.height());
  desc.MipLevels = 1;
  desc.ArraySize = 1;
  desc.SampleDesc.Count = 1;
  desc.Format = DXGI_FORMAT_R32_FLOAT;
  desc.Usage = D3D11_USAGE_DEFAULT;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA init = {};
  init.pSysMem = noise.data().data();
  init.SysMemPitch = static_cast<UINT>(noise.width()) * sizeof(float);
  if (FAILED(device->CreateTexture2D(&desc, &init, &noise_tex)) ||
      FAILED(device->CreateShaderResourceView(noise_tex.Get(), nullptr, &noise_srv))) {
    if (error) *error = "创建噪声纹理失败";
    return false;
  }
  noise_w = noise.width();
  noise_h = noise.height();
  return true;
}

bool GpuMaskRenderer::Impl::ensureFields(const camera_mask::NoiseTexture& noise, int w, int h,
                                         float tile, std::string* error) {
  if (fields_tex && fields_w == w && fields_h == h && fields_tile == tile) return true;
  noise.fields(w, h, tile, fx, fy);
  std::vector<float> rg(static_cast<size_t>(w) * static_cast<size_t>(h) * 2u);
  for (size_t i = 0; i < fx.size(); ++i) {
    rg[i * 2u] = fx[i];
    rg[i * 2u + 1u] = fy[i];
  }
  fields_srv.Reset();
  fields_tex.Reset();
  D3D11_TEXTURE2D_DESC desc = {};
  desc.Width = static_cast<UINT>(w);
  desc.Height = static_cast<UINT>(h);
  desc.MipLevels = 1;
  desc.ArraySize = 1;
  desc.SampleDesc.Count = 1;
  desc.Format = DXGI_FORMAT_R32G32_FLOAT;
  desc.Usage = D3D11_USAGE_DEFAULT;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA init = {};
  init.pSysMem = rg.data();
  init.SysMemPitch = static_cast<UINT>(w) * 2u * sizeof(float);
  if (FAILED(device->CreateTexture2D(&desc, &init, &fields_tex)) ||
      FAILED(device->CreateShaderResourceView(fields_tex.Get(), nullptr, &fields_srv))) {
    if (error) *error = "创建噪声场纹理失败";
    return false;
  }
  fields_w = w;
  fields_h = h;
  fields_tile = tile;
  return true;
}

bool GpuMaskRenderer::Impl::ensureQuadBuffer(ComPtr<ID3D11Buffer>& vb, size_t& capacity,
                                             size_t needed, std::string* error) {
  if (vb && capacity >= needed) return true;
  vb.Reset();
  const size_t quads = std::max<size_t>(needed, 64);
  D3D11_BUFFER_DESC desc = {};
  desc.ByteWidth = static_cast<UINT>(quads * 6u * sizeof(QuadVertex));
  desc.Usage = D3D11_USAGE_DYNAMIC;
  desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  if (FAILED(device->CreateBuffer(&desc, nullptr, &vb))) {
    if (error) *error = "创建四边形顶点缓冲失败";
    return false;
  }
  capacity = quads;
  return true;
}

bool GpuMaskRenderer::render(const uint8_t* src_bgra, int width, int height, int stride,
                             const camera_mask::RenderData& rd,
                             const camera_mask::NoiseTexture& noise,
                             const camera_mask::Params& params, std::vector<uint8_t>& out_bgra,
                             std::string* error) {
  if (!ready_ || !src_bgra || width <= 0 || height <= 0 || stride < width * 4) {
    if (error) *error = "GPU 渲染参数无效";
    return false;
  }
  // 不支持的特性：回退到 CPU 合成。
  if (rd.block_px > 1 || rd.lines_distortion > 0.f) {
    if (error) *error = "当前参数包含 GPU 路径未实现的特性（block_px / lines_distortion）";
    return false;
  }

  Impl& im = *impl_;
  if (!im.ensureTargets(width, height, error)) return false;
  if (!im.ensureNoise(noise, error)) return false;
  if (!im.ensureFields(noise, width, height, rd.distortion_tile_px, error)) return false;

  // 上传源帧
  D3D11_MAPPED_SUBRESOURCE mapped = {};
  HRESULT hr = im.context->Map(im.src_tex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
  if (FAILED(hr)) {
    if (error) *error = "映射源纹理失败: " + hrText(hr);
    return false;
  }
  for (int y = 0; y < height; ++y) {
    std::memcpy(static_cast<uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
                src_bgra + static_cast<size_t>(y) * static_cast<size_t>(stride),
                static_cast<size_t>(width) * 4u);
  }
  im.context->Unmap(im.src_tex.Get(), 0);

  // 拆分四边形
  std::vector<QuadVertex> block_verts;
  std::vector<QuadVertex> disp_verts;
  block_verts.reserve(rd.e0_quads * 6u);
  disp_verts.reserve(rd.e1_quads * 6u);
  auto pushQuad = [](std::vector<QuadVertex>& out, const camera_mask::BillboardQuad& q) {
    const float fw = q.x1 - q.x0;
    const float fh = q.y1 - q.y0;
    const QuadVertex v0 = {q.x0, q.y0, 0.f, 0.f, static_cast<float>(q.frame),
                           static_cast<float>(q.emitter), q.alpha, q.seed, q.x0, q.y0, fw, fh};
    const QuadVertex v1 = {q.x1, q.y0, 1.f, 0.f, static_cast<float>(q.frame),
                           static_cast<float>(q.emitter), q.alpha, q.seed, q.x0, q.y0, fw, fh};
    const QuadVertex v2 = {q.x0, q.y1, 0.f, 1.f, static_cast<float>(q.frame),
                           static_cast<float>(q.emitter), q.alpha, q.seed, q.x0, q.y0, fw, fh};
    const QuadVertex v3 = {q.x1, q.y1, 1.f, 1.f, static_cast<float>(q.frame),
                           static_cast<float>(q.emitter), q.alpha, q.seed, q.x0, q.y0, fw, fh};
    out.push_back(v0);
    out.push_back(v1);
    out.push_back(v2);
    out.push_back(v2);
    out.push_back(v1);
    out.push_back(v3);
  };
  for (const camera_mask::BillboardQuad& q : rd.quads) {
    if (q.emitter == 0) {
      pushQuad(block_verts, q);
    } else if (q.alpha > 0.f) {
      pushQuad(disp_verts, q);
    }
  }

  auto uploadVerts = [&](ComPtr<ID3D11Buffer>& vb, size_t& capacity,
                         const std::vector<QuadVertex>& verts) {
    if (verts.empty()) return true;
    const size_t quads = verts.size() / 6u;
    if (!im.ensureQuadBuffer(vb, capacity, quads, error)) return false;
    D3D11_MAPPED_SUBRESOURCE m = {};
    if (FAILED(im.context->Map(vb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
      if (error) *error = "映射顶点缓冲失败";
      return false;
    }
    std::memcpy(m.pData, verts.data(), verts.size() * sizeof(QuadVertex));
    im.context->Unmap(vb.Get(), 0);
    return true;
  };
  if (!uploadVerts(im.vb_block, im.vb_block_quads, block_verts)) return false;
  if (!uploadVerts(im.vb_disp, im.vb_disp_quads, disp_verts)) return false;

  // 常量缓冲
  QuadCB qcb = {};
  qcb.frame_size[0] = static_cast<float>(width);
  qcb.frame_size[1] = static_cast<float>(height);
  im.context->UpdateSubresource(im.cb_quad.Get(), 0, nullptr, &qcb, 0, 0);

  BlockCB bcb = {};
  bcb.frame_size[0] = static_cast<float>(width);
  bcb.frame_size[1] = static_cast<float>(height);
  bcb.noise_size[0] = static_cast<float>(noise.width());
  bcb.noise_size[1] = static_cast<float>(noise.height());
  bcb.subuv = static_cast<float>(std::max(1, rd.e0_subuv));
  bcb.thr = rd.e0_threshold;
  bcb.exponent = rd.e0_alpha_exponent;
  bcb.max_alpha = rd.e0_max_alpha;
  bcb.block_color[0] = rd.tint_r * rd.tint_strength / 255.f;
  bcb.block_color[1] = rd.tint_g * rd.tint_strength / 255.f;
  bcb.block_color[2] = rd.tint_b * rd.tint_strength / 255.f;
  im.context->UpdateSubresource(im.cb_block.Get(), 0, nullptr, &bcb, 0, 0);

  DispCB dcb = {};
  dcb.frame_size[0] = static_cast<float>(width);
  dcb.frame_size[1] = static_cast<float>(height);
  dcb.strength[0] = rd.distortion_strength_x;
  dcb.strength[1] = rd.distortion_strength_y;
  im.context->UpdateSubresource(im.cb_disp.Get(), 0, nullptr, &dcb, 0, 0);

  FinalCB fcb = {};
  fcb.frame_size[0] = static_cast<float>(width);
  fcb.frame_size[1] = static_cast<float>(height);
  fcb.tint[0] = rd.tint_r / 255.f;
  fcb.tint[1] = rd.tint_g / 255.f;
  fcb.tint[2] = rd.tint_b / 255.f;
  fcb.tint_strength = rd.tint_strength;
  fcb.use_tint = rd.tint_strength > 0.f ? 1.f : 0.f;
  im.context->UpdateSubresource(im.cb_final.Get(), 0, nullptr, &fcb, 0, 0);

  D3D11_VIEWPORT vp = {};
  vp.Width = static_cast<float>(width);
  vp.Height = static_cast<float>(height);
  vp.MaxDepth = 1.f;
  im.context->RSSetViewports(1, &vp);
  im.context->RSSetState(im.raster.Get());
  im.context->IASetInputLayout(im.quad_layout.Get());
  im.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

  // 1) 块状压暗：源帧 -> block_tex，再叠加块四边形
  im.context->CopyResource(im.block_tex.Get(), im.src_tex.Get());
  ID3D11RenderTargetView* rtv = im.block_rtv.Get();
  im.context->OMSetRenderTargets(1, &rtv, nullptr);
  const float blend_factor[4] = {0.f, 0.f, 0.f, 0.f};
  im.context->OMSetBlendState(im.block_blend.Get(), blend_factor, 0xffffffff);
  im.context->VSSetShader(im.quad_vs.Get(), nullptr, 0);
  im.context->PSSetShader(im.block_ps.Get(), nullptr, 0);
  ID3D11Buffer* cbs[1] = {im.cb_quad.Get()};
  im.context->VSSetConstantBuffers(0, 1, cbs);
  ID3D11Buffer* pcb[1] = {im.cb_block.Get()};
  im.context->PSSetConstantBuffers(0, 1, pcb);
  ID3D11ShaderResourceView* noise_srv = im.noise_srv.Get();
  im.context->PSSetShaderResources(0, 1, &noise_srv);
  ID3D11SamplerState* nearest = im.nearest_sampler.Get();
  im.context->PSSetSamplers(0, 1, &nearest);
  if (!block_verts.empty()) {
    const UINT stride = sizeof(QuadVertex);
    const UINT offset = 0;
    ID3D11Buffer* vb = im.vb_block.Get();
    im.context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    im.context->Draw(static_cast<UINT>(block_verts.size()), 0);
  }

  // 2) 位移场
  rtv = im.disp_rtv.Get();
  im.context->OMSetRenderTargets(1, &rtv, nullptr);
  const float zero[4] = {0.f, 0.f, 0.f, 0.f};
  im.context->ClearRenderTargetView(im.disp_rtv.Get(), zero);
  im.context->OMSetBlendState(im.disp_blend.Get(), blend_factor, 0xffffffff);
  im.context->PSSetShader(im.disp_ps.Get(), nullptr, 0);
  ID3D11Buffer* dcb_buf[1] = {im.cb_disp.Get()};
  im.context->PSSetConstantBuffers(0, 1, dcb_buf);
  ID3D11ShaderResourceView* fields_srv = im.fields_srv.Get();
  im.context->PSSetShaderResources(0, 1, &fields_srv);
  ID3D11SamplerState* linear = im.linear_sampler.Get();
  im.context->PSSetSamplers(0, 1, &linear);
  if (!disp_verts.empty()) {
    const UINT stride = sizeof(QuadVertex);
    const UINT offset = 0;
    ID3D11Buffer* vb = im.vb_disp.Get();
    im.context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    im.context->Draw(static_cast<UINT>(disp_verts.size()), 0);
  }

  // 3) 全屏合成
  rtv = im.final_rtv.Get();
  im.context->OMSetRenderTargets(1, &rtv, nullptr);
  im.context->OMSetBlendState(nullptr, blend_factor, 0xffffffff);
  im.context->IASetInputLayout(nullptr);
  im.context->VSSetShader(im.full_vs.Get(), nullptr, 0);
  im.context->PSSetShader(im.final_ps.Get(), nullptr, 0);
  ID3D11Buffer* fcb_buf[1] = {im.cb_final.Get()};
  im.context->PSSetConstantBuffers(0, 1, fcb_buf);
  ID3D11ShaderResourceView* srvs[3] = {im.block_srv.Get(), im.disp_srv.Get(),
                                       im.fields_srv.Get()};
  im.context->PSSetShaderResources(0, 3, srvs);
  im.context->PSSetSamplers(0, 1, &linear);
  im.context->Draw(3, 0);

  // 回读
  im.context->CopyResource(im.staging.Get(), im.final_tex.Get());
  D3D11_MAPPED_SUBRESOURCE read = {};
  hr = im.context->Map(im.staging.Get(), 0, D3D11_MAP_READ, 0, &read);
  if (FAILED(hr)) {
    if (error) *error = "回读失败: " + hrText(hr);
    return false;
  }
  out_bgra.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
  for (int y = 0; y < height; ++y) {
    std::memcpy(out_bgra.data() + static_cast<size_t>(y) * static_cast<size_t>(width) * 4u,
                static_cast<const uint8_t*>(read.pData) + static_cast<size_t>(y) * read.RowPitch,
                static_cast<size_t>(width) * 4u);
  }
  im.context->Unmap(im.staging.Get(), 0);

  // 解除绑定，避免后续渲染读取仍在使用的目标
  ID3D11ShaderResourceView* null_srvs[3] = {nullptr, nullptr, nullptr};
  im.context->PSSetShaderResources(0, 3, null_srvs);
  im.context->OMSetRenderTargets(0, nullptr, nullptr);
  return true;
}

}  // namespace camera_mask_win
