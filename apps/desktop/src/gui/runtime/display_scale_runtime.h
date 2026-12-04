/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _DISPLAY_SCALE_RUNTIME_H_
#define _DISPLAY_SCALE_RUNTIME_H_

// Host-side helpers that read and change the operating system's display scale.
// The controller only ever sees the resulting percentage, so these stay close
// to the native platform APIs instead of leaking them into the session code.

#include <display_scale.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <Windows.h>

#else
#include <unistd.h>
#endif

namespace crossdesk {

#if defined(_WIN32)

// The effective scale is what the system reports for its primary display. The
// LogPixels value alone is not authoritative on Windows 10/11 because scaling
// is stored per display and only applied when a session starts.
inline int EffectiveWindowsScalePercent() {
  using GetDpiForSystemFn = UINT(WINAPI *)(VOID);
  static const auto get_dpi_for_system = []() -> GetDpiForSystemFn {
    const HMODULE user32 = GetModuleHandleW(L"user32.dll");
    return user32 ? reinterpret_cast<GetDpiForSystemFn>(
                        GetProcAddress(user32, "GetDpiForSystem"))
                  : nullptr;
  }();
  UINT dpi = 0;
  if (get_dpi_for_system) dpi = get_dpi_for_system();
  if (dpi == 0) {
    HDC dc = GetDC(nullptr);
    const int log_pixels = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    dpi = log_pixels > 0 ? UINT(log_pixels) : 96;
  }
  if (dpi < 48 || dpi > 960) return 100;
  return int(std::lround(double(dpi) * 100.0 / 96.0));
}

inline bool WriteDisplayDesktopDword(HKEY key, const wchar_t *name, DWORD value) {
  return RegSetValueExW(key, name, 0, REG_DWORD,
                        reinterpret_cast<const BYTE *>(&value),
                        sizeof(value)) == ERROR_SUCCESS;
}

inline int ReadDisplayDesktopDword(HKEY key, const wchar_t *name, int fallback) {
  DWORD value = 0;
  DWORD size = sizeof(value);
  DWORD type = 0;
  if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE *>(&value),
                       &size) != ERROR_SUCCESS ||
      type != REG_DWORD)
    return fallback;
  return int(static_cast<std::int32_t>(value));
}

// SPI_SETLOGICALDPIOVERRIDE: session-wide DPI override expressed as a step of
// 25 percentage points relative to the value the display recommends. It is what
// makes a scale change take effect without signing out.
inline constexpr UINT kSpiSetLogicalDpiOverride = 0x009F;
inline constexpr UINT kSpiFlagsApplyNow = SPIF_UPDATEINIFILE | SPIF_SENDCHANGE;

// Reads the scale step a display stores as DpiValue. The first entry under
// PerMonitorSettings belongs to the primary display; -1 means the system keeps
// no per-display entry, which happens on older builds.
inline int StoredWindowsScaleOffset() {
  HKEY desktop = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_READ,
                    &desktop) != ERROR_SUCCESS)
    return -1;
  int offset = -1;
  HKEY settings = nullptr;
  if (RegOpenKeyExW(desktop, L"PerMonitorSettings", 0, KEY_READ, &settings) ==
      ERROR_SUCCESS) {
    wchar_t name[256] = {};
    DWORD length = DWORD(std::size(name) - 1);
    if (RegEnumKeyExW(settings, 0, name, &length, nullptr, nullptr, nullptr,
                      nullptr) == ERROR_SUCCESS) {
      name[length] = L'\0';
      HKEY display = nullptr;
      if (RegOpenKeyExW(settings, name, 0, KEY_READ, &display) == ERROR_SUCCESS) {
        DWORD value = 0;
        DWORD size = sizeof(value);
        DWORD type = 0;
        if (RegQueryValueExW(display, L"DpiValue", nullptr, &type,
                             reinterpret_cast<BYTE *>(&value),
                             &size) == ERROR_SUCCESS &&
            type == REG_DWORD)
          offset = int(static_cast<std::int32_t>(value));
        RegCloseKey(display);
      }
    }
    RegCloseKey(settings);
  }
  RegCloseKey(desktop);
  return offset;
}

// Windows picks the scale from a list that starts at the value it recommends for
// the display and continues in 25 percentage point steps, so the step to request
// is (percent - recommended) / 25. No public API exposes that recommended value;
// it is recovered once, on the first call, while the process-level DPI cache
// still matches the step that is stored in the registry. Caching it also keeps
// repeated changes working, because GetDpiForSystem never changes again inside a
// running process and would otherwise shift the derived value on every request.
inline int RecommendedWindowsScalePercent() {
  static const int recommended = []() {
    const int stored_offset = StoredWindowsScaleOffset();
    if (stored_offset < 0) return EffectiveWindowsScalePercent();
    return EffectiveWindowsScalePercent() - stored_offset * 25;
  }();
  return recommended;
}

// GetDpiForSystem reports the scale the process started with, so the registry
// step is the authoritative live value here: recommended + 25 per step.
inline int GetHostDisplayScalePercent() {
  const int offset = StoredWindowsScaleOffset();
  if (offset < 0) return EffectiveWindowsScalePercent();
  return std::clamp(RecommendedWindowsScalePercent() + offset * 25,
                    kMinDisplayScalePercent, kMaxDisplayScalePercent);
}

// Applies a scale change live. Windows stores the scale per display as a step
// offset from the recommended value in
// Control Panel\Desktop\PerMonitorSettings\<display>\DpiValue; writing that value
// alone would only be picked up at the next sign-in, so the same offset is also
// handed to SPI_SETLOGICALDPIOVERRIDE, which the shell applies immediately.
inline bool SetHostDisplayScalePercent(int percent) {
  if (!ValidDisplayScalePercent(percent) || percent == 0) return false;
  HKEY desktop = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0,
                    KEY_READ | KEY_WRITE, &desktop) != ERROR_SUCCESS)
    return false;
  WriteDisplayDesktopDword(desktop, L"LogPixels",
                           DWORD(std::lround(96.0 * percent / 100.0)));
  WriteDisplayDesktopDword(desktop, L"Win8DpiScaling", 1);
  WriteDisplayDesktopDword(desktop, L"Win8DpiScalingApplied", 1);

  const int recommended_percent = RecommendedWindowsScalePercent();
  const int offset =
      int(std::lround(double(percent - recommended_percent) / 25.0));
  bool wrote_any = false;
  HKEY settings = nullptr;
  if (RegOpenKeyExW(desktop, L"PerMonitorSettings", 0, KEY_READ | KEY_WRITE,
                    &settings) == ERROR_SUCCESS) {
    wchar_t name[256] = {};
    DWORD index = 0;
    while (true) {
      DWORD length = DWORD(std::size(name) - 1);
      const LONG status = RegEnumKeyExW(settings, index++, name, &length, nullptr,
                                        nullptr, nullptr, nullptr);
      if (status == ERROR_NO_MORE_ITEMS) break;
      if (status != ERROR_SUCCESS) break;
      name[length] = L'\0';
      HKEY display = nullptr;
      if (RegOpenKeyExW(settings, name, 0, KEY_READ | KEY_WRITE, &display) !=
          ERROR_SUCCESS)
        continue;
      WriteDisplayDesktopDword(display, L"DpiValue",
                               DWORD(static_cast<std::uint32_t>(offset)));
      // Negative steps are passed as their two's complement, which is exactly
      // what casting to UINT produces.
      SystemParametersInfoW(kSpiSetLogicalDpiOverride,
                            static_cast<UINT>(offset), nullptr,
                            kSpiFlagsApplyNow);
      wrote_any = true;
      RegCloseKey(display);
    }
    RegCloseKey(settings);
  }
  if (!wrote_any)
    SystemParametersInfoW(kSpiSetLogicalDpiOverride,
                          static_cast<UINT>(offset), nullptr, kSpiFlagsApplyNow);
  RegCloseKey(desktop);

  DWORD_PTR result = 0;
  SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                      reinterpret_cast<LPARAM>(L"Display"),
                      SMTO_ABORTIFHUNG | SMTO_NOTIMEOUTIFNOTHUNG, 1000, &result);
  return true;
}



#elif defined(__linux__) && !defined(__OHOS__)

inline std::string RunDisplayScaleCommand(const std::string &command) {
  std::string output;
  FILE *pipe = popen((command + " 2>/dev/null").c_str(), "r");
  if (!pipe)
    return output;
  char buffer[256];
  while (fgets(buffer, sizeof(buffer), pipe))
    output += buffer;
  pclose(pipe);
  return output;
}

inline std::string DesktopEnvironment() {
  const char *desktop = std::getenv("XDG_CURRENT_DESKTOP");
  if (!desktop)
    desktop = std::getenv("DESKTOP_SESSION");
  return desktop ? std::string(desktop) : std::string();
}

inline int GetHostDisplayScalePercent() {
  const auto desktop = DesktopEnvironment();
  if (desktop.find("KDE") != std::string::npos) {
    for (const char *tool : {"kreadconfig6", "kreadconfig5"}) {
      const auto value = RunDisplayScaleCommand(std::string(tool) +
                                                " --file kdeglobals --group KScreen "
                                                "--key ScaleFactor");
      if (!value.empty())
        return int(std::lround(std::atof(value.c_str()) * 100.0));
    }
    return 100;
  }
  if (desktop.find("GNOME") != std::string::npos ||
      desktop.find("Unity") != std::string::npos) {
    const auto value = RunDisplayScaleCommand(
        "gsettings get org.gnome.desktop.interface text-scaling-factor");
    if (!value.empty())
      return int(std::lround(std::atof(value.c_str()) * 100.0));
  }
  // X11 fallback: report the current DPI the session advertises.
  const auto dpi = RunDisplayScaleCommand("xrdb -query | grep -i '^Xft.dpi:'");
  const auto colon = dpi.find(':');
  if (colon != std::string::npos)
    return int(std::lround(std::atof(dpi.c_str() + colon + 1) * 100.0 / 96.0));
  return 100;
}

inline bool SetHostDisplayScalePercent(int percent) {
  if (!ValidDisplayScalePercent(percent) || percent == 0)
    return false;
  char factor[16] = {};
  std::snprintf(factor, sizeof(factor), "%.2f", double(percent) / 100.0);
  const auto desktop = DesktopEnvironment();
  if (desktop.find("KDE") != std::string::npos) {
    for (const char *tool : {"kwriteconfig6", "kwriteconfig5"}) {
      const std::string command = std::string(tool) +
                                  " --file kdeglobals --group KScreen --key "
                                  "ScaleFactor " + factor;
      if (std::system(command.c_str()) == 0) {
        RunDisplayScaleCommand(
            "qdbus org.kde.KWin /KWin reconfigure >/dev/null 2>&1");
        return true;
      }
    }
    return false;
  }
  if (desktop.find("GNOME") != std::string::npos ||
      desktop.find("Unity") != std::string::npos) {
    const std::string command =
        std::string("gsettings set org.gnome.desktop.interface "
                    "text-scaling-factor ") + factor;
    return std::system(command.c_str()) == 0;
  }
  char dpi[32] = {};
  std::snprintf(dpi, sizeof(dpi), "xrandr --dpi %.0f",
                double(percent) * 96.0 / 100.0);
  return std::system(dpi) == 0;
}

#else

inline int GetHostDisplayScalePercent() { return 100; }

inline bool SetHostDisplayScalePercent(int) { return false; }

#endif

} // namespace crossdesk

#endif
