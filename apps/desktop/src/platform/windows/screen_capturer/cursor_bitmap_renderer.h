/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _CURSOR_BITMAP_RENDERER_H_
#define _CURSOR_BITMAP_RENDERER_H_

#include <windows.h>

#include <cstdint>
#include <vector>

namespace crossdesk {

// A cursor rasterised into 32-bpp BGRA with straight alpha, ready to be
// uploaded as a texture by the GPU-side compositor.
struct CursorBitmap {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> bgra;
};

// Draws the cursor at (0, 0) into a width x height buffer. Returns false for a
// hidden or missing cursor, in which case the buffer is left zeroed.
bool RenderCursorBitmap(const CURSORINFO& cursor, int width, int height,
                        CursorBitmap* bitmap);

// Same, at the cursor's own bitmap size.
bool RenderCursorBitmap(const CURSORINFO& cursor, CursorBitmap* bitmap);

}  // namespace crossdesk

#endif
