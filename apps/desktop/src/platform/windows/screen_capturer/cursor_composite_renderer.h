/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _CURSOR_COMPOSITE_RENDERER_H_
#define _CURSOR_COMPOSITE_RENDERER_H_

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

#include "cursor_bitmap_renderer.h"
#include "cursor_composite_rect.h"

namespace crossdesk {

// Blends a cursor bitmap into a BGRA render target on the GPU. The geometry
// comes from PlanCursorComposite(), so clipping and hotspot translation are
// already decided when Draw() runs; this class only uploads pixels and issues
// one alpha-blended draw limited by a scissor rect.
class CursorCompositeRenderer {
 public:
  bool Initialize(ID3D11Device* device);
  bool Available() const { return available_; }

  // target must be bound as a render target by the caller (state is saved and
  // restored around the draw).
  bool Draw(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
            const CursorCompositePlan& plan, const CursorBitmap& bitmap);

 private:
  bool EnsureCursorTexture(ID3D11DeviceContext* context,
                           const CursorBitmap& bitmap);
  bool EnsureConstants(ID3D11DeviceContext* context,
                       const CursorCompositePlan& plan,
                       const CursorBitmap& bitmap);

  Microsoft::WRL::ComPtr<ID3D11Device> device_;
  Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex_shader_;
  Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel_shader_;
  Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
  Microsoft::WRL::ComPtr<ID3D11BlendState> blend_;
  Microsoft::WRL::ComPtr<ID3D11RasterizerState> scissored_;
  Microsoft::WRL::ComPtr<ID3D11RasterizerState> unclipped_;
  Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> cursor_texture_;
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> cursor_view_;
  int texture_width_ = 0;
  int texture_height_ = 0;
  bool available_ = false;
};

}  // namespace crossdesk

#endif
