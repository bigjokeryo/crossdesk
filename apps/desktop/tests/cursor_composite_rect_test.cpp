/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

// Checks the geometry that the GPU-side cursor compositor relies on. The
// rectangle math is the part that can silently put the cursor in the wrong
// place, so it is verified without a device or a desktop. Clipping cases use a
// monochrome cursor because Windows only reports a meaningful hotspot for
// cursors; icons carry an arbitrary one.

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <vector>

#include "cursor_composite_rect.h"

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

bool SameRect(const RECT& a, LONG left, LONG top, LONG right, LONG bottom) {
  return a.left == left && a.top == top && a.right == right &&
         a.bottom == bottom;
}

bool SameSize(const RECT& a, LONG width, LONG height) {
  return a.right - a.left == width && a.bottom - a.top == height;
}

void PrintRect(const char* label, const RECT& r) {
  std::printf("  %s = (%ld,%ld,%ld,%ld)\n", label, r.left, r.top, r.right,
              r.bottom);
}

HICON MakeColorIcon(int width, int height) {
  const size_t pixels = static_cast<size_t>(width) * height;
  std::vector<uint32_t> color_bits(pixels, 0xFF00FF00u);
  const size_t mask_stride = ((static_cast<size_t>(width) + 31) / 32) * 4;
  std::vector<uint8_t> mask_bits(mask_stride * height, 0);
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

// Monochrome cursors store the AND/XOR masks in one bitmap, which is the case
// where the declared height has to be halved, and they keep the hotspot.
HICON MakeMonochromeCursor(int width, int height, int hotspot_x,
                           int hotspot_y) {
  const size_t mask_stride = ((static_cast<size_t>(width) + 31) / 32) * 4;
  std::vector<uint8_t> and_bits(mask_stride * height, 0xFF);
  std::vector<uint8_t> xor_bits(mask_stride * height, 0x00);
  return CreateCursor(nullptr, hotspot_x, hotspot_y, width, height,
                      and_bits.data(), xor_bits.data());
}

CURSORINFO ShownCursor(HICON cursor, LONG x, LONG y) {
  CURSORINFO info{};
  info.cbSize = sizeof(info);
  info.flags = CURSOR_SHOWING;
  info.hCursor = cursor;
  info.ptScreenPos = {x, y};
  return info;
}

CURSORINFO StoppedCursor(HICON cursor, LONG x, LONG y) {
  CURSORINFO info = ShownCursor(cursor, x, y);
  info.flags = 0;
  return info;
}

void Run(const char* name) { std::printf("-- %s\n", name); }

}  // namespace

int main() {
  Run("color icon metrics");
  HICON color = MakeColorIcon(32, 32);
  Check(color != nullptr, "color icon created");
  int width = 0, height = 0;
  POINT hotspot{};
  Check(crossdesk::CursorImageMetrics(color, &width, &height, &hotspot),
        "color metrics readable");
  Check(width == 32 && height == 32, "color icon is 32x32");

  Run("monochrome cursor metrics");
  HICON mono = MakeMonochromeCursor(32, 32, 4, 4);
  Check(mono != nullptr, "monochrome cursor created");
  Check(crossdesk::CursorImageMetrics(mono, &width, &height, &hotspot),
        "monochrome metrics readable");
  Check(width == 32 && height == 32,
        "monochrome height is the drawn height, not the doubled bitmap");
  Check(hotspot.x == 4 && hotspot.y == 4, "monochrome hotspot preserved");

  Run("inside the monitor");
  {
    const CURSORINFO cursor = ShownCursor(color, 100, 200);
    const auto plan = crossdesk::PlanCursorComposite(0, 0, 1920, 1080, cursor);
    Check(plan.composite, "cursor inside is composited");
    Check(SameRect(plan.source, 0, 0, 32, 32), "whole image sampled");
    Check(SameSize(plan.dest, 32, 32), "cursor keeps its size");
    Check(plan.image_width == 32 && plan.image_height == 32, "image size kept");
  }

  Run("hotspot translated into texture pixels");
  {
    const CURSORINFO cursor = ShownCursor(mono, 100, 200);
    const auto plan = crossdesk::PlanCursorComposite(0, 0, 1920, 1080, cursor);
    Check(plan.composite, "cursor inside is composited");
    Check(SameRect(plan.dest, 96, 196, 128, 228), "dest shifted by the hotspot");
    Check(SameRect(plan.source, 0, 0, 32, 32), "whole image sampled");
  }

  Run("clipped by the left edge");
  {
    const CURSORINFO cursor = ShownCursor(mono, 0, 100);
    const auto plan = crossdesk::PlanCursorComposite(0, 0, 1920, 1080, cursor);
    Check(plan.composite, "half-off cursor still composited");
    Check(SameRect(plan.dest, 0, 96, 28, 128), "dest clipped at x = 0");
    Check(SameRect(plan.source, 4, 0, 32, 32), "source skips the hidden part");
    PrintRect("dest", plan.dest);
    PrintRect("source", plan.source);
  }

  Run("clipped by the right edge");
  {
    const CURSORINFO cursor = ShownCursor(mono, 1910, 100);
    const auto plan = crossdesk::PlanCursorComposite(0, 0, 1920, 1080, cursor);
    Check(plan.composite, "cursor over the right edge composited");
    Check(SameRect(plan.dest, 1906, 96, 1920, 128),
          "dest clipped at the texture width");
    Check(SameRect(plan.source, 0, 0, 14, 32), "source stops at the edge");
  }

  Run("outside the monitor");
  {
    const CURSORINFO cursor = ShownCursor(mono, -100, -100);
    const auto plan = crossdesk::PlanCursorComposite(0, 0, 1920, 1080, cursor);
    Check(!plan.composite, "cursor outside is not composited");
  }

  Run("secondary monitor to the left");
  {
    const CURSORINFO cursor = ShownCursor(mono, -1900, 50);
    const auto plan =
        crossdesk::PlanCursorComposite(-1920, 0, 1920, 1080, cursor);
    Check(plan.composite, "cursor on a negative-origin monitor composited");
    Check(SameRect(plan.dest, 16, 46, 48, 78), "dest translated into texture");
    Check(SameRect(plan.source, 0, 0, 32, 32), "whole image sampled");
  }

  Run("cursor left of a negative-origin monitor");
  {
    const CURSORINFO cursor = ShownCursor(mono, -2000, 50);
    const auto plan =
        crossdesk::PlanCursorComposite(-1920, 0, 1920, 1080, cursor);
    Check(!plan.composite, "cursor on another monitor is skipped");
  }

  Run("cursor pinned to the top-left corner");
  {
    const CURSORINFO cursor = ShownCursor(mono, 0, 0);
    const auto plan = crossdesk::PlanCursorComposite(0, 0, 1920, 1080, cursor);
    Check(plan.composite, "cursor at the origin composited");
    Check(SameRect(plan.dest, 0, 0, 28, 28), "dest clipped to the texture");
    Check(SameRect(plan.source, 4, 4, 32, 32), "source starts at the hotspot");
  }

  Run("hidden or missing cursor");
  {
    const auto hidden =
        crossdesk::PlanCursorComposite(0, 0, 1920, 1080,
                                       StoppedCursor(mono, 100, 100));
    Check(!hidden.composite, "hidden cursor is skipped");
    const auto missing = crossdesk::PlanCursorComposite(
        0, 0, 1920, 1080, ShownCursor(nullptr, 100, 100));
    Check(!missing.composite, "null cursor skipped");
  }

  Run("empty texture");
  {
    const CURSORINFO cursor = ShownCursor(mono, 100, 100);
    Check(!crossdesk::PlanCursorComposite(0, 0, 0, 1080, cursor).composite,
          "zero-width texture skipped");
    Check(!crossdesk::PlanCursorComposite(0, 0, 1920, -1, cursor).composite,
          "negative height skipped");
  }

  if (color) DestroyIcon(color);
  if (mono) DestroyCursor(mono);

  if (failures) {
    std::printf("%d of %d checks failed\n", failures, checks);
    return 1;
  }
  std::printf("all %d checks passed\n", checks);
  return 0;
}
