/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

// Verifies the GPU cursor compositor against a WARP rasteriser: a software
// device the test can read back from. The real capture path uses the hardware
// device, but blending and scissoring behave identically for the cases below.

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <vector>

#include "cursor_composite_rect.h"
#include "cursor_composite_renderer.h"

namespace {

int failures = 0;
int checks = 0;

void Check(bool condition, const char* what) {
  ++checks;
  if (!condition) {
    ++failures;
    std::printf("FAIL %s\n", what);
  }
}

struct Rgba {
  int r;
  int g;
  int b;
  int a;
};

bool CreateWarpDevice(Microsoft::WRL::ComPtr<ID3D11Device>* device,
                      Microsoft::WRL::ComPtr<ID3D11DeviceContext>* context) {
  UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
  const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0,
                                      D3D_FEATURE_LEVEL_10_1,
                                      D3D_FEATURE_LEVEL_10_0};
  HRESULT result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                     flags, levels, 3, D3D11_SDK_VERSION,
                                     device->ReleaseAndGetAddressOf(), nullptr,
                                     context->ReleaseAndGetAddressOf());
  if (FAILED(result)) {
    result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                               flags, levels, 3, D3D11_SDK_VERSION,
                               device->ReleaseAndGetAddressOf(), nullptr,
                               context->ReleaseAndGetAddressOf());
  }
  return SUCCEEDED(result);
}

// A BGRA cursor bitmap filled with one colour; alpha is per bitmap so the
// blend test can use a translucent cursor.
crossdesk::CursorBitmap MakeCursor(int width, int height, int b, int g, int r,
                                   int a) {
  crossdesk::CursorBitmap bitmap;
  bitmap.width = width;
  bitmap.height = height;
  bitmap.bgra.resize(static_cast<size_t>(width) * height * 4);
  for (int i = 0; i < width * height; ++i) {
    bitmap.bgra[static_cast<size_t>(i) * 4 + 0] = static_cast<uint8_t>(b);
    bitmap.bgra[static_cast<size_t>(i) * 4 + 1] = static_cast<uint8_t>(g);
    bitmap.bgra[static_cast<size_t>(i) * 4 + 2] = static_cast<uint8_t>(r);
    bitmap.bgra[static_cast<size_t>(i) * 4 + 3] = static_cast<uint8_t>(a);
  }
  return bitmap;
}

Rgba ReadBack(ID3D11Device* device, ID3D11DeviceContext* context,
              ID3D11Texture2D* source, int width, int height, int x, int y) {
  D3D11_TEXTURE2D_DESC desc{};
  source->GetDesc(&desc);
  desc.Usage = D3D11_USAGE_STAGING;
  desc.BindFlags = 0;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  desc.MiscFlags = 0;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
  if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return {};
  context->CopyResource(staging.Get(), source);
  D3D11_MAPPED_SUBRESOURCE map{};
  if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return {};
  const auto* row = static_cast<const uint8_t*>(map.pData) +
                    static_cast<size_t>(y) * map.RowPitch;
  const auto* pixel = row + static_cast<size_t>(x) * 4;
  Rgba colour{pixel[2], pixel[1], pixel[0], pixel[3]};
  context->Unmap(staging.Get(), 0);
  (void)width;
  (void)height;
  return colour;
}

void TestOpaqueCursor() {
  using namespace crossdesk;
  Microsoft::WRL::ComPtr<ID3D11Device> device;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
  if (!CreateWarpDevice(&device, &context)) {
    std::printf("SKIP no D3D11 device available\n");
    return;
  }

  const int width = 64;
  const int height = 64;
  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = width;
  desc.Height = height;
  desc.MipLevels = desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.Usage = D3D11_USAGE_DEFAULT;
  desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> target;
  Check(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &target)),
        "target texture created");
  Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
  Check(SUCCEEDED(device->CreateRenderTargetView(target.Get(), nullptr, &view)),
        "target view created");
  const float background[4] = {10.f / 255.f, 20.f / 255.f, 30.f / 255.f, 1.f};
  context->ClearRenderTargetView(view.Get(), background);

  CursorCompositeRenderer renderer;
  Check(renderer.Initialize(device.Get()), "renderer initialises on WARP");
  Check(renderer.Available(), "renderer reports available");

  CursorCompositePlan plan{};
  plan.composite = true;
  plan.dest = RECT{16, 16, 24, 24};
  plan.source = RECT{0, 0, 8, 8};
  plan.image_width = 8;
  plan.image_height = 8;
  const auto cursor = MakeCursor(8, 8, 0, 0, 255, 255);  // opaque red
  Check(renderer.Draw(context.Get(), view.Get(), plan, cursor),
        "opaque cursor draws");

  const Rgba inside = ReadBack(device.Get(), context.Get(), target.Get(), width,
                               height, 20, 20);
  Check(inside.r == 255 && inside.g == 0 && inside.b == 0,
        "cursor pixel replaced the background");
  const Rgba outside = ReadBack(device.Get(), context.Get(), target.Get(),
                                width, height, 4, 4);
  Check(outside.r == 10 && outside.g == 20 && outside.b == 30,
        "background outside the cursor rect is untouched");

  // Translucent cursor: 50 % red over the background.
  context->ClearRenderTargetView(view.Get(), background);
  CursorCompositePlan translucent = plan;
  const auto half = MakeCursor(8, 8, 0, 0, 255, 128);
  Check(renderer.Draw(context.Get(), view.Get(), translucent, half),
        "translucent cursor draws");
  const Rgba blended = ReadBack(device.Get(), context.Get(), target.Get(),
                                width, height, 20, 20);
  Check(blended.r > 125 && blended.r < 140, "alpha blend mixes both colours");
  Check(blended.g >= 8 && blended.g <= 12 && blended.b >= 12 && blended.b <= 18,
        "alpha blend mixes the background through");

  // A plan that hangs off the edge must be clipped by the scissor rect and
  // still keep the in-bounds part of the cursor.
  CursorCompositePlan clipped = plan;
  clipped.dest = RECT{-4, -4, 4, 4};
  clipped.source = RECT{4, 4, 12, 12};
  const auto opaque = MakeCursor(8, 8, 0, 0, 255, 255);
  Check(renderer.Draw(context.Get(), view.Get(), clipped, opaque),
        "clipped cursor draws");
  const Rgba edge = ReadBack(device.Get(), context.Get(), target.Get(), width,
                             height, 1, 1);
  Check(edge.r == 255 && edge.g == 0 && edge.b == 0,
        "visible part of a clipped cursor is drawn");

  // A plan that is fully outside changes nothing and must be rejected by the
  // renderer rather than silently drawing.
  CursorCompositePlan outside_plan = plan;
  outside_plan.dest = RECT{100, 100, 108, 108};
  Check(!renderer.Draw(context.Get(), view.Get(), outside_plan, opaque),
        "fully off-target plan is rejected");

  CursorCompositePlan disabled = plan;
  disabled.composite = false;
  Check(!renderer.Draw(context.Get(), view.Get(), disabled, opaque),
        "plan without composite is rejected");

  CursorBitmap empty;
  Check(!renderer.Draw(context.Get(), view.Get(), plan, empty),
        "empty bitmap is rejected");
}

void TestInitializeGuards() {
  using namespace crossdesk;
  CursorCompositeRenderer renderer;
  Check(!renderer.Initialize(nullptr), "null device is rejected");
  Check(!renderer.Available(), "renderer stays unavailable");
}

}  // namespace

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  TestInitializeGuards();
  TestOpaqueCursor();
  std::printf("%s: %d checks, %d failure(s)\n",
              failures == 0 ? "PASS" : "FAIL", checks, failures);
  return failures == 0 ? 0 : 1;
}
