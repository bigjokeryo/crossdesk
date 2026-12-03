#include "nv12_convert.h"

#include <algorithm>
#include <thread>
#include <vector>

#include "libyuv.h"

namespace crossdesk {
namespace {

// A band has to be worth the thread: below this many rows the conversion is
// shorter than the join itself.
constexpr int kMinRowsPerBand = 64;

// One worker thread costs ~50 us to start, so more than four bids never pay
// off for a single 1080p frame.
constexpr int kMaxConvertThreads = 4;

}  // namespace

int Nv12ConvertThreadCount() {
  const unsigned available = std::thread::hardware_concurrency();
  const int hardware = static_cast<int>(available == 0 ? 2 : available);
  // Leave one core for capture and encoding.
  return std::clamp(hardware - 1, 1, kMaxConvertThreads);
}

int ConvertBgraToNv12Parallel(const uint8_t* bgra, int bgra_stride, int width,
                              int height, uint8_t* y, int y_stride,
                              uint8_t* uv, int uv_stride, int max_threads) {
  if (bgra == nullptr || y == nullptr || uv == nullptr || width <= 0 ||
      height <= 0) {
    return -1;
  }
  if ((height & 1) != 0) {
    // NV12 interleaves two rows of chroma, so an odd height has no defined
    // destination. Callers already round the captured size down to even.
    return -1;
  }

  const int band_count =
      std::clamp(height / kMinRowsPerBand, 1, std::max(max_threads, 1));
  if (band_count <= 1) {
    return libyuv::ARGBToNV12(bgra, bgra_stride, y, y_stride, uv, uv_stride,
                              width, height);
  }

  // Split into `band_count` bands of an even number of rows.
  std::vector<int> band_start(band_count + 1, 0);
  const int pairs = height / 2;
  for (int band = 1; band < band_count; ++band) {
    const int pair = pairs * band / band_count;
    band_start[band] = pair * 2;
  }
  band_start[band_count] = height;

  std::vector<int> status(band_count, 0);
  auto convert = [&](int band) {
    const int start = band_start[band];
    const int rows = band_start[band + 1] - start;
    if (rows <= 0) {
      return;
    }
    status[band] = libyuv::ARGBToNV12(
        bgra + static_cast<size_t>(start) * bgra_stride, bgra_stride,
        y + static_cast<size_t>(start) * y_stride, y_stride,
        uv + static_cast<size_t>(start / 2) * uv_stride, uv_stride, width,
        rows);
  };

  std::vector<std::thread> workers;
  workers.reserve(band_count - 1);
  for (int band = 1; band < band_count; ++band) {
    workers.emplace_back(convert, band);
  }
  convert(0);
  for (auto& worker : workers) {
    worker.join();
  }

  for (const int result : status) {
    if (result != 0) {
      return result;
    }
  }
  return 0;
}

}  // namespace crossdesk
