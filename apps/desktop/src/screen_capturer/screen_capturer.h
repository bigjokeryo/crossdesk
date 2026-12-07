/*
 * @Author: DI JUNKUN
 * @Date: 2023-12-15
 * Copyright (c) 2023 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _SCREEN_CAPTURER_H_
#define _SCREEN_CAPTURER_H_

#include <chrono>
#include <functional>

#include "display_info.h"
#include "minirtc.h"

namespace crossdesk {

class PrivacyController;

class ScreenCapturer {
 public:
  // HarmonyOS AVScreenCapture supports capture rates up to 60 FPS.
#ifdef __OHOS__
  static constexpr bool kSupportsHighFrameRate = false;
#else
  static constexpr bool kSupportsHighFrameRate = true;
#endif
  // Control-only notification. The next frame starts a new capture sequence.
  static constexpr int kBackendReset = -1;
  // Display geometry/availability changed; keep the session and privacy intent.
  static constexpr int kDisplayTopologyChanged = -2;
  // Control-only notification. The desktop has been unchanged for a while and
  // the backend is about to re-emit the settled frame; the session should
  // request a keyframe for this stream so the frame encoded during motion is
  // replaced by a sharp reconstruction.
  static constexpr int kRefineFrameHint = -3;
  // Offer the last change once after a 15 fps viewer's sampling interval.
  static constexpr auto kFinalFrameRefreshDelay = std::chrono::milliseconds(67);
  // Give joining or recovering viewers another copy of a still desktop.
  static constexpr auto kIdleRefreshInterval = std::chrono::seconds(1);
  // Re-emit the settled desktop once this long after the last present so text
  // that blurred during motion sharpens when the desktop goes quiet.
  static constexpr auto kQuiescentRefineDelay = std::chrono::milliseconds(300);
  // |stream_id| is a logical MiniRTC stream ID (DisplayN), not a platform
  // display name or physical handle. |native_frame| is borrowed for the
  // duration of the callback; retain its owner before using it asynchronously.
  typedef std::function<void(unsigned char* data, int size, int width,
                             int height, const char* stream_id,
                             const MiniRtcNativeVideoFrame* native_frame)>
      cb_desktop_data;

 public:
  virtual ~ScreenCapturer() {}

 public:
  virtual int Init(const int fps, cb_desktop_data cb) = 0;
  virtual void SetPrivacyController(PrivacyController*) {}
  virtual int Destroy() = 0;
  virtual int Start(bool show_cursor) = 0;
  virtual int Stop() = 0;
  virtual int Pause(int monitor_index) = 0;
  virtual int Resume(int monitor_index) = 0;

  virtual std::vector<DisplayInfo> GetDisplayInfoList() = 0;
  virtual int SwitchTo(int monitor_index) = 0;
  virtual int ResetToInitialMonitor() = 0;
  // Append virtual methods to preserve existing WGC plugin vtable slots.
  // Backends without index reporting retain the default primary index.
  virtual int GetCurrentMonitorIndex() const { return 0; }
  // Called on the UI thread. Publish a settled topology only if the host can
  // admit its stream count for the next connection.
  virtual bool RefreshIdleDisplays(const std::function<bool(size_t)>&) { return false; }
  virtual void SetCaptureFrameRate(int fps) {}
};
}  // namespace crossdesk
#endif
