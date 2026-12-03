/*
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 *
 * Exercises the parallel BGRA -> NV12 conversion that E1-c puts on the capture
 * thread. The conversion itself lives in libyuv, so what is checked here is the
 * banding: that every split produces byte-identical output to a single-threaded
 * conversion, that odd heights and short bands are rejected instead of
 * producing half-written planes, and that the advertised thread count stays in
 * the range the caller budgets for.
 */

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "libyuv.h"
#include "screen_capturer/nv12_convert.h"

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

// Deterministic pattern with both low and high frequencies, so a band that
// misses a row or reads the previous band's chroma shows up as a byte diff.
void FillPattern(std::vector<uint8_t>* bgra, int width, int height, int stride) {
  bgra->assign(static_cast<size_t>(stride) * height, 0);
  for (int row = 0; row < height; ++row) {
    uint8_t* line = bgra->data() + static_cast<size_t>(row) * stride;
    for (int column = 0; column < width; ++column) {
      uint8_t* pixel = line + column * 4;
      pixel[0] = static_cast<uint8_t>((column * 7 + row * 3) & 0xff);
      pixel[1] = static_cast<uint8_t>((column * 2 + row * 11) & 0xff);
      pixel[2] = static_cast<uint8_t>((column * 5 + row * 5) & 0xff);
      pixel[3] = 0xff;
    }
  }
}

void CheckMatchesSingleThread(int width, int height, int stride, int threads) {
  std::vector<uint8_t> bgra;
  FillPattern(&bgra, width, height, stride);

  const size_t y_plane = static_cast<size_t>(width) * height;
  std::vector<uint8_t> reference(y_plane * 3 / 2, 0xab);
  const int reference_status =
      libyuv::ARGBToNV12(bgra.data(), stride, reference.data(), width,
                         reference.data() + y_plane, width, width, height);

  std::vector<uint8_t> converted(y_plane * 3 / 2, 0);
  const int status = crossdesk::ConvertBgraToNv12Parallel(
      bgra.data(), stride, width, height, converted.data(), width,
      converted.data() + y_plane, width, threads);

  Check(reference_status == 0, "reference conversion succeeds");
  Check(status == 0, "parallel conversion succeeds");
  Check(converted == reference, "parallel output matches single-thread output");
}

void CheckBandedSizes() {
  // Tall enough to split into several bands, and the awkward case where the
  // row count is not a multiple of the band count.
  CheckMatchesSingleThread(320, 512, 320 * 4, 4);
  CheckMatchesSingleThread(322, 361 * 2, 322 * 4, 3);
  CheckMatchesSingleThread(16, 64, 16 * 4, 4);
  // Wide but short: fewer rows than a band, so it must fall through to a single
  // conversion rather than spawning threads.
  CheckMatchesSingleThread(640, 8, 640 * 4, 4);
}

void CheckStridedSource() {
  // The DXGI path maps a staging texture whose stride can exceed the width.
  CheckMatchesSingleThread(100, 120, 100 * 4 + 64, 2);
}

void CheckRejections() {
  std::vector<uint8_t> bgra(64 * 4 * 64, 0);
  std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0);
  const size_t y_plane = 64 * 64;

  Check(crossdesk::ConvertBgraToNv12Parallel(bgra.data(), 64 * 4, 64, 65,
                                             nv12.data(), 64,
                                             nv12.data() + y_plane, 64, 2) != 0,
        "odd height is rejected");
  Check(crossdesk::ConvertBgraToNv12Parallel(nullptr, 64 * 4, 64, 64,
                                             nv12.data(), 64,
                                             nv12.data() + y_plane, 64, 2) != 0,
        "null source is rejected");
  Check(crossdesk::ConvertBgraToNv12Parallel(bgra.data(), 64 * 4, 0, 64,
                                             nv12.data(), 64,
                                             nv12.data() + y_plane, 64, 2) != 0,
        "zero width is rejected");
  Check(crossdesk::ConvertBgraToNv12Parallel(bgra.data(), 64 * 4, 64, 64,
                                             nullptr, 64, nv12.data() + y_plane,
                                             64, 2) != 0,
        "null destination is rejected");
}

void CheckThreadCount() {
  const int threads = crossdesk::Nv12ConvertThreadCount();
  Check(threads >= 1, "thread count is at least one");
  Check(threads <= 4, "thread count stays within the cap");
}

// Reports what this machine actually does, so the gain E1-c claims can be
// checked instead of estimated. Kept out of the pass/fail checks: timing on a
// shared CI box is not a regression signal.
void Benchmark() {
  constexpr int kWidth = 1920;
  constexpr int kHeight = 1080;
  constexpr int kIterations = 20;
  const int stride = kWidth * 4;

  std::vector<uint8_t> bgra;
  FillPattern(&bgra, kWidth, kHeight, stride);
  const size_t y_plane = static_cast<size_t>(kWidth) * kHeight;
  std::vector<uint8_t> nv12(y_plane * 3 / 2, 0);

  const int threads = crossdesk::Nv12ConvertThreadCount();
  auto measure = [&](int band_threads) {
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kIterations; ++i) {
      crossdesk::ConvertBgraToNv12Parallel(
          bgra.data(), stride, kWidth, kHeight, nv12.data(), kWidth,
          nv12.data() + y_plane, kWidth, band_threads);
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    return std::chrono::duration<double, std::milli>(elapsed).count() /
           kIterations;
  };

  const double single = measure(1);
  const double parallel = measure(threads);
  std::printf("bench 1920x1080: single %.2f ms, %d threads %.2f ms (%.2fx)\n",
              single, threads, parallel, single / parallel);
}

}  // namespace

int main(int argc, char** argv) {
  CheckBandedSizes();
  CheckStridedSource();
  CheckRejections();
  CheckThreadCount();
  if (argc > 1 && std::strcmp(argv[1], "--bench") == 0) {
    Benchmark();
  }

  if (g_failures == 0) {
    std::printf("all %d checks passed\n", g_checks);
    return 0;
  }
  std::printf("%d of %d checks failed\n", g_failures, g_checks);
  return 1;
}
