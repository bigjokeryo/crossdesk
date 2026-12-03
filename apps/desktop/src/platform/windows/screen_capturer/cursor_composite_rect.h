/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _CURSOR_COMPOSITE_RECT_H_
#define _CURSOR_COMPOSITE_RECT_H_

#include <windows.h>

#include <algorithm>
#include <cstdint>

namespace crossdesk {

// Where a cursor bitmap has to be sampled and drawn when the cursor is
// composited on the GPU side: dest is in captured-texture pixels, source is the
// matching part of the cursor image once the bitmap runs past the texture.
struct CursorCompositePlan {
  bool composite = false;
  RECT dest{};
  RECT source{};
  int image_width = 0;
  int image_height = 0;
};

namespace cursor_detail {

// ICONINFO owns two GDI bitmaps; release them as soon as the metrics are read.
inline bool ReadIconInfo(HICON cursor, ICONINFO* info) {
  if (!cursor || !info) return false;
  if (!GetIconInfo(cursor, info)) return false;
  if (!info->hbmColor && !info->hbmMask) return false;
  return true;
}

inline void ReleaseIconInfo(ICONINFO* info) {
  if (info->hbmColor) DeleteObject(info->hbmColor);
  if (info->hbmMask) DeleteObject(info->hbmMask);
  info->hbmColor = nullptr;
  info->hbmMask = nullptr;
}

}  // namespace cursor_detail

// Monochrome cursors keep their mask and colour bits in one bitmap, so the
// declared height is twice the drawn height.
inline bool CursorImageMetrics(HICON cursor, int* width, int* height,
                               POINT* hotspot) {
  if (!width || !height || !hotspot) return false;
  ICONINFO info{};
  if (!cursor_detail::ReadIconInfo(cursor, &info)) return false;
  BITMAP bitmap{};
  const HBITMAP surface = info.hbmColor ? info.hbmColor : info.hbmMask;
  const bool read = GetObject(surface, sizeof(bitmap), &bitmap) != 0;
  const bool monochrome = info.hbmColor == nullptr;
  *hotspot = {static_cast<LONG>(info.xHotspot),
              static_cast<LONG>(info.yHotspot)};
  cursor_detail::ReleaseIconInfo(&info);
  if (!read) return false;
  *width = static_cast<int>(bitmap.bmWidth);
  *height = monochrome ? static_cast<int>(bitmap.bmHeight) / 2
                       : static_cast<int>(bitmap.bmHeight);
  return *width > 0 && *height > 0;
}

// The captured texture is one monitor at native resolution, so cursor positions
// are translated from virtual-screen coordinates into texture pixels. Returns a
// plan with composite == false when the cursor is hidden, unreadable or
// entirely outside the captured area.
inline CursorCompositePlan PlanCursorComposite(int monitor_left, int monitor_top,
                                               int texture_width,
                                               int texture_height,
                                               const CURSORINFO& cursor) {
  CursorCompositePlan plan;
  if (texture_width <= 0 || texture_height <= 0) return plan;
  if (!(cursor.flags & CURSOR_SHOWING)) return plan;
  int width = 0, height = 0;
  POINT hotspot{};
  if (!CursorImageMetrics(cursor.hCursor, &width, &height, &hotspot))
    return plan;

  const int64_t left =
      static_cast<int64_t>(cursor.ptScreenPos.x) - monitor_left - hotspot.x;
  const int64_t top =
      static_cast<int64_t>(cursor.ptScreenPos.y) - monitor_top - hotspot.y;
  const RECT drawn{static_cast<LONG>(left), static_cast<LONG>(top),
                   static_cast<LONG>(left + width),
                   static_cast<LONG>(top + height)};
  const RECT clipped{std::max<LONG>(drawn.left, 0),
                     std::max<LONG>(drawn.top, 0),
                     std::min<LONG>(drawn.right, texture_width),
                     std::min<LONG>(drawn.bottom, texture_height)};
  if (clipped.left >= clipped.right || clipped.top >= clipped.bottom)
    return plan;

  plan.composite = true;
  plan.dest = clipped;
  plan.source = {clipped.left - drawn.left, clipped.top - drawn.top,
                 clipped.right - drawn.left, clipped.bottom - drawn.top};
  plan.image_width = width;
  plan.image_height = height;
  return plan;
}

}  // namespace crossdesk

#endif
