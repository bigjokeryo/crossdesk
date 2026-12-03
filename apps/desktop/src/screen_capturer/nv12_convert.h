#pragma once

#include <cstdint>

namespace crossdesk {

// How many worker threads a full-frame BGRA -> NV12 conversion may use on this
// machine. Never below one; capped so a single frame does not spawn more
// threads than the conversion actually benefits from.
int Nv12ConvertThreadCount();

// Converts a top-down BGRA image into NV12 planes. `height` must be even and
// both destination planes must be contiguous with `y_stride` equal to `width`.
// Bands are split on even row boundaries so the interleaved chroma plane stays
// consistent; `max_threads <= 1` converts on the calling thread. Returns the
// libyuv status code (0 on success).
int ConvertBgraToNv12Parallel(const uint8_t* bgra, int bgra_stride, int width,
                              int height, uint8_t* y, int y_stride,
                              uint8_t* uv, int uv_stride, int max_threads);

}  // namespace crossdesk
