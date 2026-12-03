/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "cursor_bitmap_renderer.h"

#include <cstring>

#include "cursor_composite_rect.h"

namespace crossdesk {
namespace {

struct Dib {
  HDC dc = nullptr;
  HBITMAP bitmap = nullptr;
  HGDIOBJ previous = nullptr;
  void* bits = nullptr;

  ~Dib() {
    if (dc && previous) SelectObject(dc, previous);
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
  }

  bool Init(int width, int height) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;  // top-down, matching the texture rows
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) return false;
    previous = SelectObject(dc, bitmap);
    std::memset(bits, 0, static_cast<size_t>(width) * height * 4);
    return true;
  }

  // Colour-keyed mask used to recover transparency for cursors that carry no
  // alpha channel (monochrome cursors).
  bool DrawMask(const CURSORINFO& cursor, int width, int height) {
    return DrawIconEx(dc, 0, 0, cursor.hCursor, width, height, 0, nullptr,
                      DI_MASK) != FALSE;
  }

  bool DrawImage(const CURSORINFO& cursor, int width, int height) {
    return DrawIconEx(dc, 0, 0, cursor.hCursor, width, height, 0, nullptr,
                      DI_NORMAL) != FALSE;
  }
};

bool HasAlpha(const uint8_t* bgra, int width, int height) {
  const size_t pixels = static_cast<size_t>(width) * height;
  for (size_t i = 0; i < pixels; ++i) {
    if (bgra[i * 4 + 3] != 0) return true;
  }
  return false;
}

}  // namespace

bool RenderCursorBitmap(const CURSORINFO& cursor, int width, int height,
                        CursorBitmap* bitmap) {
  if (!bitmap || width <= 0 || height <= 0) return false;
  bitmap->width = width;
  bitmap->height = height;
  bitmap->bgra.assign(static_cast<size_t>(width) * height * 4, 0);
  if (!(cursor.flags & CURSOR_SHOWING) || !cursor.hCursor) return false;

  Dib image;
  if (!image.Init(width, height) || !image.DrawImage(cursor, width, height))
    return false;
  GdiFlush();
  std::memcpy(bitmap->bgra.data(), image.bits,
              static_cast<size_t>(width) * height * 4);

  if (HasAlpha(bitmap->bgra.data(), width, height)) return true;

  // Monochrome cursors draw opaque black and white pixels, so the alpha has to
  // come from the mask: masked pixels are transparent, the rest opaque.
  Dib mask;
  if (!mask.Init(width, height) || !mask.DrawMask(cursor, width, height))
    return false;
  GdiFlush();
  const auto* mask_rgba = static_cast<const uint8_t*>(mask.bits);
  for (size_t i = 0, pixels = static_cast<size_t>(width) * height; i < pixels;
       ++i) {
    const bool transparent = mask_rgba[i * 4] != 0;
    bitmap->bgra[i * 4 + 3] = transparent ? 0 : 255;
  }
  return true;
}

bool RenderCursorBitmap(const CURSORINFO& cursor, CursorBitmap* bitmap) {
  if (!bitmap) return false;
  int width = 0, height = 0;
  POINT hotspot{};
  if (!CursorImageMetrics(cursor.hCursor, &width, &height, &hotspot))
    return false;
  return RenderCursorBitmap(cursor, width, height, bitmap);
}

}  // namespace crossdesk
