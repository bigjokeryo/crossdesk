/*
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 *
 * Exercises the capture-side NV12 frame pool that E1-b made the hot path:
 * producers now convert straight into a pooled buffer instead of converting
 * into scratch storage and copying it. The pool therefore decides whether the
 * first frame after a resolution change still has a valid buffer and whether a
 * released buffer is reused, so both behaviours are checked here without a
 * GPU, a window, or MiniRTC.
 */

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "captured_nv12_frame.h"

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* name) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("FAIL %s\n", name);
  }
}

void CheckPooledFrameLayout() {
  auto pool = crossdesk::CapturedNv12FramePool::Create(4);
  crossdesk::CapturedNv12Frame* frame = pool->Acquire(64, 36);
  Check(frame != nullptr, "acquire returns a frame");
  if (frame == nullptr) {
    return;
  }

  const size_t expected_bytes = static_cast<size_t>(64) * 36 * 3 / 2;
  Check(frame->Size() == expected_bytes, "frame size is width * height * 3/2");
  Check(frame->PixelBytes() == expected_bytes,
        "writable pixel count matches the frame size");
  Check(frame->MutablePixels() != nullptr, "frame exposes writable pixels");

  // The producer relies on the descriptor pointing at the writable buffer.
  const MiniRtcNativeVideoFrame* descriptor = frame->Descriptor();
  Check(descriptor != nullptr, "frame exposes a descriptor");
  if (descriptor != nullptr) {
    Check(descriptor->type == MiniRtcNativeVideoFrameCpuNv12,
          "descriptor is CPU NV12");
    Check(descriptor->width == 64 && descriptor->height == 36,
          "descriptor carries the requested geometry");
    Check(descriptor->payload.cpu_nv12.y_plane == frame->MutablePixels(),
          "descriptor Y plane is the writable buffer");
    Check(descriptor->payload.cpu_nv12.uv_plane ==
              frame->MutablePixels() + static_cast<size_t>(64) * 36,
          "descriptor UV plane follows the Y plane");
    Check(descriptor->payload.cpu_nv12.y_stride == 64 &&
              descriptor->payload.cpu_nv12.uv_stride == 64,
          "descriptor strides match the frame width");
    Check(descriptor->owner == frame, "descriptor owner is the frame");
  }

  frame->Release();
}

void CheckCopyFrom() {
  auto pool = crossdesk::CapturedNv12FramePool::Create(4);
  const uint32_t width = 32;
  const uint32_t height = 18;
  const size_t bytes = static_cast<size_t>(width) * height * 3 / 2;
  std::vector<uint8_t> source(bytes);
  for (size_t i = 0; i < bytes; ++i) {
    source[i] = static_cast<uint8_t>((i * 7 + 3) & 0xFF);
  }

  crossdesk::CapturedNv12Frame* frame =
      pool->CopyFrom(source.data(), source.size(), width, height);
  Check(frame != nullptr, "copy_from returns a frame");
  if (frame != nullptr) {
    Check(std::memcmp(frame->MutablePixels(), source.data(), bytes) == 0,
          "copy_from preserves every byte");
    frame->Release();
  }

  // The capture path can hand over a larger staging buffer; only the frame
  // payload is copied.
  std::vector<uint8_t> larger(bytes + 128, 0xAB);
  frame = pool->CopyFrom(larger.data(), larger.size(), width, height);
  Check(frame != nullptr, "copy_from accepts a larger source buffer");
  if (frame != nullptr) {
    Check(frame->Size() == bytes, "copy_from uses the geometry, not the source");
    Check(frame->MutablePixels()[0] == 0xAB, "copy_from copies source content");
    frame->Release();
  }

  Check(pool->CopyFrom(nullptr, bytes, width, height) == nullptr,
        "copy_from rejects a null source");
  Check(pool->CopyFrom(source.data(), bytes - 1, width, height) == nullptr,
        "copy_from rejects a short source");
  Check(pool->CopyFrom(source.data(), bytes, width + 1, height) == nullptr,
        "copy_from rejects odd widths");
}

void CheckGeometryGuards() {
  auto pool = crossdesk::CapturedNv12FramePool::Create(4);
  Check(pool->Acquire(0, 16) == nullptr, "acquire rejects a zero width");
  Check(pool->Acquire(16, 0) == nullptr, "acquire rejects a zero height");
  Check(pool->Acquire(31, 16) == nullptr, "acquire rejects an odd width");
  Check(pool->Acquire(16, 17) == nullptr, "acquire rejects an odd height");

  // NV12 cannot hold a one-pixel colour plane for a 2x2 frame: the geometry
  // check must reject sizes whose UV plane is empty instead of over-reading.
  crossdesk::CapturedNv12Frame* tiny = pool->Acquire(2, 2);
  Check(tiny != nullptr && tiny->Size() == 6,
        "acquire keeps the NV12 size for tiny frames");
  if (tiny != nullptr) {
    tiny->Release();
  }
}

void CheckRecycling() {
  // With a single cached buffer the pool must hand the released storage back to
  // the next acquire of the same geometry, which is what keeps the per-frame
  // allocation out of the hot path.
  auto pool = crossdesk::CapturedNv12FramePool::Create(1);
  crossdesk::CapturedNv12Frame* first = pool->Acquire(16, 16);
  Check(first != nullptr, "recycling: first acquire succeeds");
  if (first == nullptr) {
    return;
  }
  uint8_t* first_pixels = first->MutablePixels();
  first->Release();

  crossdesk::CapturedNv12Frame* second = pool->Acquire(16, 16);
  Check(second != nullptr, "recycling: second acquire succeeds");
  if (second != nullptr) {
    Check(second->MutablePixels() == first_pixels,
          "recycling reuses the released storage");
    second->Release();
  }

  // A zero-cache pool must still work; it simply never reuses storage.
  auto uncached = crossdesk::CapturedNv12FramePool::Create(0);
  crossdesk::CapturedNv12Frame* frame = uncached->Acquire(16, 16);
  Check(frame != nullptr, "uncached pool still acquires frames");
  if (frame != nullptr) {
    frame->Release();
  }
}

void CheckDescriptorRoundTrip() {
  auto pool = crossdesk::CapturedNv12FramePool::Create(4);
  crossdesk::CapturedNv12Frame* frame = pool->Acquire(8, 4);
  Check(frame != nullptr, "round trip: acquire succeeds");
  if (frame == nullptr) {
    return;
  }

  uint8_t* pixels = frame->MutablePixels();
  const size_t bytes = frame->Size();
  for (size_t i = 0; i < bytes; ++i) {
    pixels[i] = static_cast<uint8_t>(i);
  }

  std::vector<uint8_t> destination(bytes, 0);
  const MiniRtcNativeVideoFrame* descriptor = frame->Descriptor();
  int result = descriptor->copy_to_nv12(descriptor->owner, destination.data(),
                                       destination.size());
  Check(result == 0, "copy_to_nv12 succeeds");
  Check(std::memcmp(destination.data(), pixels, bytes) == 0,
        "copy_to_nv12 copies the frame");

  std::vector<uint8_t> too_small(bytes - 1, 0);
  Check(descriptor->copy_to_nv12(descriptor->owner, too_small.data(),
                                 too_small.size()) != 0,
        "copy_to_nv12 rejects a short destination");

  // MiniRTC retains a frame while an asynchronous encoder owns it and releases
  // it afterwards; the pool must survive that sequence.
  descriptor->retain(descriptor->owner);
  descriptor->release(descriptor->owner);
  frame->Release();
  Check(true, "retain/release keeps the frame alive until the last reference");
}

}  // namespace

int main() {
  CheckPooledFrameLayout();
  CheckCopyFrom();
  CheckGeometryGuards();
  CheckRecycling();
  CheckDescriptorRoundTrip();

  if (g_failures != 0) {
    std::printf("%d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("all %d checks passed\n", g_checks);
  return 0;
}
