/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "cursor_composite_renderer.h"

#include <d3dcompiler.h>

#include <cstring>

#include "rd_log.h"

namespace crossdesk {
namespace {

const char kShader[] = R"(
cbuffer CursorRect : register(b0) {
  float4 dest;    // left, top, right, bottom in render-target pixels
  float4 source;  // left, top, right, bottom inside the cursor texture
  float4 image;   // cursor texture width, height, 0, 0
};

Texture2D cursor_texture : register(t0);
SamplerState cursor_sampler : register(s0);

struct VSOut {
  float4 position : SV_POSITION;
};

// Full-screen triangle; the scissor rect decides which pixels are touched.
VSOut VSMain(uint id : SV_VertexID) {
  float2 corner = float2(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0);
  VSOut output;
  output.position = float4(corner, 0.0, 1.0);
  return output;
}

float4 PSMain(VSOut input) : SV_TARGET {
  float2 span = max(dest.zw - dest.xy, float2(1.0, 1.0));
  float2 uv = (input.position.xy - dest.xy) / span;
  float2 texel = source.xy + uv * (source.zw - source.xy);
  return cursor_texture.Sample(cursor_sampler, texel / image.xy);
}
)";

struct Constants {
  float dest[4];
  float source[4];
  float image[4];
};

Microsoft::WRL::ComPtr<ID3DBlob> Compile(const char* entry, const char* target) {
  Microsoft::WRL::ComPtr<ID3DBlob> code, errors;
  const HRESULT result = D3DCompile(kShader, sizeof(kShader) - 1, nullptr,
                                    nullptr, nullptr, entry, target,
                                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code,
                                    &errors);
  if (FAILED(result)) {
    LOG_WARN("cursor compositor: {} failed to compile ({:#x})", entry,
             static_cast<unsigned>(result));
    return {};
  }
  return code;
}

}  // namespace

bool CursorCompositeRenderer::Initialize(ID3D11Device* device) {
  if (available_) return true;
  if (!device) return false;
  device_ = device;

  const auto vertex_code = Compile("VSMain", "vs_4_0");
  const auto pixel_code = Compile("PSMain", "ps_4_0");
  if (!vertex_code || !pixel_code) return false;
  if (FAILED(device_->CreateVertexShader(vertex_code->GetBufferPointer(),
                                         vertex_code->GetBufferSize(), nullptr,
                                         &vertex_shader_)) ||
      FAILED(device_->CreatePixelShader(pixel_code->GetBufferPointer(),
                                        pixel_code->GetBufferSize(), nullptr,
                                        &pixel_shader_)))
    return false;

  D3D11_SAMPLER_DESC sampler{};
  sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
  sampler.AddressU = sampler.AddressV = sampler.AddressW =
      D3D11_TEXTURE_ADDRESS_CLAMP;
  sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
  sampler.MaxLOD = D3D11_FLOAT32_MAX;
  if (FAILED(device_->CreateSamplerState(&sampler, &sampler_))) return false;

  D3D11_BLEND_DESC blend{};
  blend.RenderTarget[0].BlendEnable = TRUE;
  blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
  blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
  blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
  blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
  blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
  blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
  blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
  if (FAILED(device_->CreateBlendState(&blend, &blend_))) return false;

  D3D11_RASTERIZER_DESC rasterizer{};
  rasterizer.FillMode = D3D11_FILL_SOLID;
  rasterizer.CullMode = D3D11_CULL_NONE;
  rasterizer.DepthClipEnable = TRUE;
  rasterizer.ScissorEnable = TRUE;
  if (FAILED(device_->CreateRasterizerState(&rasterizer, &scissored_)))
    return false;

  D3D11_BUFFER_DESC buffer{};
  buffer.ByteWidth = sizeof(Constants);
  buffer.Usage = D3D11_USAGE_DEFAULT;
  buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  if (FAILED(device_->CreateBuffer(&buffer, nullptr, &constants_))) return false;

  available_ = true;
  return true;
}

bool CursorCompositeRenderer::EnsureCursorTexture(
    ID3D11DeviceContext* context, const CursorBitmap& bitmap) {
  if (!bitmap.width || !bitmap.height ||
      bitmap.bgra.size() !=
          static_cast<size_t>(bitmap.width) * bitmap.height * 4)
    return false;
  if (cursor_texture_ && texture_width_ == bitmap.width &&
      texture_height_ == bitmap.height) {
    // Same size: reuse the texture and refresh its contents in one write.
    std::printf("[rt] reuse %dx%d a=%d\n", bitmap.width, bitmap.height, (int)bitmap.bgra[3]);
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(context->Map(cursor_texture_.Get(), 0, D3D11_MAP_WRITE_DISCARD,
                            0, &map)))
      return false;
    for (int row = 0; row < bitmap.height; ++row) {
      std::memcpy(static_cast<uint8_t*>(map.pData) +
                      static_cast<size_t>(row) * map.RowPitch,
                  bitmap.bgra.data() +
                      static_cast<size_t>(row) * bitmap.width * 4,
                  static_cast<size_t>(bitmap.width) * 4);
    }
    context->Unmap(cursor_texture_.Get(), 0);
    return true;
  }

  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = static_cast<UINT>(bitmap.width);
  desc.Height = static_cast<UINT>(bitmap.height);
  desc.MipLevels = desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.Usage = D3D11_USAGE_DYNAMIC;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  D3D11_SUBRESOURCE_DATA data{};
  data.pSysMem = bitmap.bgra.data();
  data.SysMemPitch = static_cast<UINT>(bitmap.width) * 4;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
  if (FAILED(device_->CreateTexture2D(&desc, &data, &texture))) return false;

  D3D11_SHADER_RESOURCE_VIEW_DESC view{};
  view.Format = desc.Format;
  view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
  view.Texture2D.MipLevels = 1;
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> resource;
  if (FAILED(device_->CreateShaderResourceView(texture.Get(), &view,
                                               &resource)))
    return false;
  cursor_texture_ = texture;
  cursor_view_ = resource;
  texture_width_ = bitmap.width;
  texture_height_ = bitmap.height;
  return true;
}

bool CursorCompositeRenderer::EnsureConstants(
    ID3D11DeviceContext* context, const CursorCompositePlan& plan,
    const CursorBitmap& bitmap) {
  Constants constants{};
  constants.dest[0] = static_cast<float>(plan.dest.left);
  constants.dest[1] = static_cast<float>(plan.dest.top);
  constants.dest[2] = static_cast<float>(plan.dest.right);
  constants.dest[3] = static_cast<float>(plan.dest.bottom);
  constants.source[0] = static_cast<float>(plan.source.left);
  constants.source[1] = static_cast<float>(plan.source.top);
  constants.source[2] = static_cast<float>(plan.source.right);
  constants.source[3] = static_cast<float>(plan.source.bottom);
  constants.image[0] = static_cast<float>(bitmap.width);
  constants.image[1] = static_cast<float>(bitmap.height);
  context->UpdateSubresource(constants_.Get(), 0, nullptr, &constants, 0, 0);
  return true;
}

bool CursorCompositeRenderer::Draw(ID3D11DeviceContext* context,
                                   ID3D11RenderTargetView* target,
                                   const CursorCompositePlan& plan,
                                   const CursorBitmap& bitmap) {
  if (!available_ || !context || !target || !plan.composite) return false;
  if (!bitmap.width || !bitmap.height) return false;

  Microsoft::WRL::ComPtr<ID3D11Resource> resource;
  target->GetResource(resource.GetAddressOf());
  Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
  if (!resource || FAILED(resource.As(&texture))) return false;
  D3D11_TEXTURE2D_DESC desc{};
  texture->GetDesc(&desc);
  const LONG target_width = static_cast<LONG>(desc.Width);
  const LONG target_height = static_cast<LONG>(desc.Height);

  D3D11_RECT scissor{plan.dest.left, plan.dest.top, plan.dest.right,
                     plan.dest.bottom};
  if (scissor.left < 0) scissor.left = 0;
  if (scissor.top < 0) scissor.top = 0;
  if (scissor.right > target_width) scissor.right = target_width;
  if (scissor.bottom > target_height) scissor.bottom = target_height;
  if (scissor.right <= scissor.left || scissor.bottom <= scissor.top)
    return false;

  if (!EnsureCursorTexture(context, bitmap) ||
      !EnsureConstants(context, plan, bitmap))
    return false;

  Microsoft::WRL::ComPtr<ID3D11RenderTargetView> saved_target;
  context->OMGetRenderTargets(1, saved_target.ReleaseAndGetAddressOf(), nullptr);
  Microsoft::WRL::ComPtr<ID3D11RasterizerState> saved_rasterizer;
  context->RSGetState(&saved_rasterizer);
  D3D11_RECT saved_scissor{};
  UINT scissor_count = 1;
  context->RSGetScissorRects(&scissor_count, &saved_scissor);
  D3D11_VIEWPORT saved_viewport{};
  UINT viewport_count = 1;
  context->RSGetViewports(&viewport_count, &saved_viewport);

  const D3D11_VIEWPORT viewport{0.f,
                                0.f,
                                static_cast<float>(target_width),
                                static_cast<float>(target_height),
                                0.f,
                                1.f};
  const float blend_factor[4] = {0.f, 0.f, 0.f, 0.f};
  const UINT sample_mask = 0xFFFFFFFF;
  ID3D11RenderTargetView* render_target = target;
  context->OMSetRenderTargets(1, &render_target, nullptr);
  context->OMSetBlendState(blend_.Get(), blend_factor, sample_mask);
  context->RSSetState(scissored_.Get());
  context->RSSetScissorRects(1, &scissor);
  context->RSSetViewports(1, &viewport);
  context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  context->IASetInputLayout(nullptr);
  context->VSSetShader(vertex_shader_.Get(), nullptr, 0);
  context->PSSetShader(pixel_shader_.Get(), nullptr, 0);
  ID3D11Buffer* constant_buffer = constants_.Get();
  context->VSSetConstantBuffers(0, 1, &constant_buffer);
  context->PSSetConstantBuffers(0, 1, &constant_buffer);
  ID3D11ShaderResourceView* cursor_resource = cursor_view_.Get();
  context->PSSetShaderResources(0, 1, &cursor_resource);
  ID3D11SamplerState* cursor_sampler = sampler_.Get();
  context->PSSetSamplers(0, 1, &cursor_sampler);
  context->Draw(3, 0);

  // Leave the device as it was found so the video processor still sees the
  // texture bound the way it expects.
  ID3D11ShaderResourceView* no_resource = nullptr;
  context->PSSetShaderResources(0, 1, &no_resource);
  if (saved_target) {
    ID3D11RenderTargetView* restore = saved_target.Get();
    context->OMSetRenderTargets(1, &restore, nullptr);
  } else {
    context->OMSetRenderTargets(0, nullptr, nullptr);
  }
  context->OMSetBlendState(nullptr, blend_factor, sample_mask);
  context->RSSetState(saved_rasterizer.Get());
  context->RSSetScissorRects(1, &saved_scissor);
  context->RSSetViewports(1, &saved_viewport);
  return true;
}

}  // namespace crossdesk
