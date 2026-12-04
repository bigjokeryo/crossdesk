/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _DISPLAY_SCALE_H_
#define _DISPLAY_SCALE_H_

#include <cstdint>

namespace crossdesk {

// The remote display scale mirrors the operating system's DPI scale, so the
// controller can raise or lower the host's system-wide scale factor. 0 keeps
// the host's current scale untouched (status replies echo that value).
inline constexpr int kMinDisplayScalePercent = 100;
inline constexpr int kMaxDisplayScalePercent = 300;
inline constexpr int kDisplayScaleStepPercent = 25;

inline bool ValidDisplayScalePercent(int percent) {
  return percent == 0 || (percent >= kMinDisplayScalePercent &&
                          percent <= kMaxDisplayScalePercent);
}

struct DisplayScaleChange {
  int percent = 100;
  uint32_t request_id = 0;
  bool accepted = false;
};

} // namespace crossdesk

#endif
