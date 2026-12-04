/*
 * @Author: DI JUNKUN
 * @Date: 2026-02-27
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _SCREEN_CAPTURER_DXGI_H_
#define _SCREEN_CAPTURER_DXGI_H_

#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "rd_log.h"
#include "nv12_convert.h"
#include "screen_capturer.h"
#include "stable_display_slots.h"

namespace crossdesk {

class CursorFrameCompositor;
class CapturedNv12Frame;
class CapturedNv12FramePool;
class DxgiNv12Frames;
class HdrToneMapper;
class IntelCaptureDemand;

class ScreenCapturerDxgi : public ScreenCapturer {
 public:
  explicit ScreenCapturerDxgi(const std::atomic<int>* live_frame_rate = nullptr);
  ~ScreenCapturerDxgi();

 public:
  int Init(const int fps, cb_desktop_data cb) override;
  int Destroy() override;
  int Start(bool show_cursor) override;
  int Stop() override;
  void SetCursorCapture(bool enabled) {
    show_cursor_.store(enabled, std::memory_order_relaxed);
  }

  int Pause(int monitor_index) override;
  int Resume(int monitor_index) override;

  int SwitchTo(int monitor_index) override;
  int ResetToInitialMonitor() override;

  bool NeedsHdrFallback() const { return hdr_fallback_required_.load(); }

  // Rebuild the selected output on the capture thread, never on the caller.
  void RequestTopologyRefresh() { topology_refresh_requested_.store(true); }

  // Called after Init and before Start for an unpinned, single-stream session.
  void FollowSingleOutput() { follow_single_output_ = display_info_list_.size() == 1; }

  std::vector<DisplayInfo> GetDisplayInfoList() override {
    std::lock_guard<std::mutex> lock(switch_mutex_);
    return display_info_list_;
  }
  int GetCurrentMonitorIndex() const override {
    return monitor_index_.load(std::memory_order_relaxed);
  }

 private:
  struct FrameCursor;
  bool EnumerateDisplays();
  bool CreateDuplicationForMonitor(int monitor_index);
  void CaptureLoop();
  bool QueueReadback(ID3D11Texture2D* texture, bool cursor_embedded);
  // Converts the staging texture to NV12. When a pool is supplied the result
  // is written straight into a pooled frame, which removes the extra full-frame
  // copy that used to happen when the frame was handed to the encoder.
  HRESULT ConvertFrame(ID3D11Texture2D* staging, int frame_monitor,
                       const FrameCursor& cursor, bool* cursor_embedded,
                       CursorFrameCompositor& compositor,
                       CapturedNv12FramePool* pool,
                       CapturedNv12Frame** out_frame);
  void ReleaseDuplication();
  HRESULT ReleaseAcquiredFrame();

 private:
  std::vector<DisplayInfo> display_info_list_;
  std::vector<Microsoft::WRL::ComPtr<IDXGIOutput>> outputs_;
  StableDisplaySlots display_slots_;
  bool follow_single_output_ = false;
  std::atomic<bool> topology_refresh_requested_{false};

  Microsoft::WRL::ComPtr<ID3D11Device> d3d_device_;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3d_context_;
  Microsoft::WRL::ComPtr<IDXGIOutputDuplication> duplication_;
  bool frame_acquired_ = false;  // Guarded by switch_mutex_ while capturing.
  struct ReadbackSlot {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    bool cursor_embedded = false;
  };
  std::array<ReadbackSlot, 2> readback_;
  // Oldest queued slot, or the next write slot when the queue is empty.
  unsigned read_slot_ = 0;
  unsigned pending_readbacks_ = 0;
  std::unique_ptr<DxgiNv12Frames> gpu_frames_;
  std::unique_ptr<HdrToneMapper> hdr_tone_mapper_;
  float hdr_white_scale_ = 0;
  std::atomic<bool> hdr_fallback_required_{false};
  Microsoft::WRL::ComPtr<IntelCaptureDemand> intel_demand_;
  DXGI_MODE_ROTATION rotation_ = DXGI_MODE_ROTATION_IDENTITY;
  uint64_t duplication_generation_ = 0;
  bool software_cursor_output_ = false;
  // Compose the cursor into the BGRA staging texture on the GPU instead of
  // reading the frame back. On by default; rotation/HDR outputs and a failed
  // Recomposite() fall back to the CPU path per frame. Set
  // CROSSDESK_GPU_CURSOR=0 to force the legacy CPU path.
  bool gpu_cursor_compositing_ = true;
  int last_logged_cursor_embedding_ = -1;

  std::atomic<bool> running_{false};
  std::atomic<bool> paused_{false};
  std::atomic<int> monitor_index_{0};
  std::atomic<bool> show_cursor_{true};
  std::thread thread_;
  int fps_ = 60;
  const std::atomic<int>* const live_frame_rate_;
  cb_desktop_data callback_ = nullptr;
  std::mutex switch_mutex_;

  unsigned char* nv12_frame_ = nullptr;
  // Banded BGRA -> NV12 workers for full-frame conversions (E1-c).
  const int nv12_convert_threads_ = Nv12ConvertThreadCount();
  int nv12_width_ = 0;
  int nv12_height_ = 0;
  std::vector<uint8_t> rotated_frame_;
  // E1 audit: how often the capture path falls back to the CPU detour and what
  // that detour costs. The GPU path is the zero-copy one; every CPU frame is a
  // candidate for compositing the cursor on the GPU instead.
  uint64_t gpu_path_frames_ = 0;
  uint64_t cpu_path_frames_ = 0;
  uint64_t driver_cpu_requests_ = 0;
  // E1: why frames with a visible cursor miss the zero-copy GPU composite.
  // Index 0..5: disabled / no gpu frames / composite unavailable /
  // intel demands cpu / cursor plan failed / cursor bitmap failed. Drained
  // with the same five second window as the capture-path stats.
  std::array<uint64_t, 6> gpu_gate_skips_{};
  int64_t convert_us_accum_ = 0;
  uint64_t convert_samples_ = 0;
  int64_t path_stats_ms_ = 0;
  // Breakdown of the readback path, reset with the same five second window.
  int64_t rotate_us_accum_ = 0;
  int64_t cursor_us_accum_ = 0;
  int64_t nv12_us_accum_ = 0;
  uint64_t map_attempt_count_ = 0;
  uint64_t map_miss_count_ = 0;
};
}  // namespace crossdesk

#endif
