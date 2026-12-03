/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

// The GPU compositor uploads whatever GDI rasterises here, so the buffer has to
// be BGRA with usable alpha for both colour and monochrome cursors.

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <vector>

#include "cursor_bitmap_renderer.h"

namespace {

int failures = 0;
int checks = 0;

void Check(bool condition, const char* what) {
  ++checks;
  if (!condition) {
    ++failures;
    std::printf("FAIL: %s\n", what);
  }
}

const uint8_t* Pixel(const crossdesk::CursorBitmap& bitmap, int x, int y) {
  return bitmap.bgra.data() +
         (static_cast<size_t>(y) * bitmap.width + x) * 4;
}

HICON MakeSolidIcon(int width, int height, uint8_t r, uint8_t g, uint8_t b) {
  const size_t pixels = static_cast<size_t>(width) * height;
  std::vector<uint32_t> color_bits(pixels, 0);
  for (size_t i = 0; i < pixels; ++i) {
    // BGRA in a 32-bpp DIB is 0xAARRGGBB with the alpha byte unused by GDI's
    // colour bitmap, so keep it fully opaque.
    color_bits[i] = 0xFF000000u | (static_cast<uint32_t>(r) << 16) |
                    (static_cast<uint32_t>(g) << 8) | b;
  }
  const size_t mask_stride = ((static_cast<size_t>(width) + 31) / 32) * 4;
  std::vector<uint8_t> mask_bits(mask_stride * height, 0xFF);
  HBITMAP color = CreateBitmap(width, height, 1, 32, color_bits.data());
  HBITMAP mask = CreateBitmap(width, height, 1, 1, mask_bits.data());
  if (!color || !mask) {
    if (color) DeleteObject(color);
    if (mask) DeleteObject(mask);
    return nullptr;
  }
  ICONINFO info{};
  info.fIcon = TRUE;
  info.hbmColor = color;
  info.hbmMask = mask;
  HICON icon = CreateIconIndirect(&info);
  DeleteObject(color);
  DeleteObject(mask);
  return icon;
}

HICON MakeOpaqueMonochromeCursor(int width, int height) {
  const size_t mask_stride = ((static_cast<size_t>(width) + 31) / 32) * 4;
  std::vector<uint8_t> and_bits(mask_stride * height, 0x00);  // not masked
  std::vector<uint8_t> xor_bits(mask_stride * height, 0xFF);  // white
  return CreateCursor(nullptr, 0, 0, width, height, and_bits.data(),
                      xor_bits.data());
}

CURSORINFO ShownCursor(HICON cursor) {
  CURSORINFO info{};
  info.cbSize = sizeof(info);
  info.flags = CURSOR_SHOWING;
  info.hCursor = cursor;
  info.ptScreenPos = {100, 100};
  return info;
}

void Run(const char* name) { std::printf("-- %s\n", name); }

}  // namespace

int main() {
  Run("colour cursor keeps its pixels and is fully opaque");
  {
    HICON icon = MakeSolidIcon(32, 32, 0x10, 0x80, 0x30);
    Check(icon != nullptr, "icon created");
    crossdesk::CursorBitmap bitmap;
    const bool rendered =
        crossdesk::RenderCursorBitmap(ShownCursor(icon), 32, 32, &bitmap);
    Check(rendered, "colour cursor rendered");
    Check(bitmap.width == 32 && bitmap.height == 32, "buffer sized to request");
    Check(bitmap.bgra.size() == 32u * 32u * 4u, "buffer holds rgba pixels");
    const uint8_t* p = Pixel(bitmap, 16, 16);
    Check(p[3] == 255, "colour cursor alpha is opaque");
    Check(p[2] == 0x10 && p[1] == 0x80 && p[0] == 0x30,
          "colour cursor keeps BGRA order");
    if (icon) DestroyIcon(icon);
  }

  Run("monochrome cursor gets alpha from its mask");
  {
    HICON cursor = MakeOpaqueMonochromeCursor(32, 32);
    Check(cursor != nullptr, "monochrome cursor created");
    crossdesk::CursorBitmap bitmap;
    const bool rendered =
        crossdesk::RenderCursorBitmap(ShownCursor(cursor), 32, 32, &bitmap);
    Check(rendered, "monochrome cursor rendered");
    Check(Pixel(bitmap, 16, 16)[3] == 255,
          "unmasked monochrome pixels become opaque");
    if (cursor) DestroyCursor(cursor);
  }

  Run("masked monochrome pixels stay transparent");
  {
    const size_t stride = ((32u + 31) / 32) * 4;
    std::vector<uint8_t> and_bits(stride * 32, 0xFF);  // fully masked
    std::vector<uint8_t> xor_bits(stride * 32, 0x00);
    HICON cursor = CreateCursor(nullptr, 0, 0, 32, 32, and_bits.data(),
                                xor_bits.data());
    Check(cursor != nullptr, "masked cursor created");
    crossdesk::CursorBitmap bitmap;
    Check(crossdesk::RenderCursorBitmap(ShownCursor(cursor), 32, 32, &bitmap),
          "masked cursor rendered");
    Check(Pixel(bitmap, 16, 16)[3] == 0, "masked pixels are transparent");
    if (cursor) DestroyCursor(cursor);
  }

  Run("hidden or invalid input");
  {
    crossdesk::CursorBitmap bitmap;
    CURSORINFO hidden{};
    hidden.cbSize = sizeof(hidden);
    hidden.flags = 0;
    Check(!crossdesk::RenderCursorBitmap(hidden, 32, 32, &bitmap),
          "hidden cursor rejected");
    Check(bitmap.bgra.size() == 32u * 32u * 4u, "buffer still allocated");
    Check(bitmap.bgra[3] == 0, "rejected render leaves the buffer zeroed");
    Check(!crossdesk::RenderCursorBitmap(hidden, 0, 32, &bitmap),
          "zero width rejected");
  }

  Run("own-size render");
  {
    HICON icon = MakeSolidIcon(16, 16, 0xFF, 0xFF, 0xFF);
    Check(icon != nullptr, "small icon created");
    crossdesk::CursorBitmap bitmap;
    Check(crossdesk::RenderCursorBitmap(ShownCursor(icon), &bitmap),
          "icon rendered at its own size");
    Check(bitmap.width == 16 && bitmap.height == 16, "size follows the icon");
    if (icon) DestroyIcon(icon);
  }

  if (failures) {
    std::printf("%d of %d checks failed\n", failures, checks);
    return 1;
  }
  std::printf("all %d checks passed\n", checks);
  return 0;
}
