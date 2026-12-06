// Copyright (c) 2026 CrossDesk
//
// Human-readable build label used by the status bar, the startup log and the
// feedback bundle. The desktop build number lives in
// apps/desktop/version/build.number and is bumped by scripts/version.py
// (`bump desktop build`) so a running client can be told apart from an older
// copy without inspecting file timestamps.

#pragma once

#include <string>

#include "build_number.h"

// CROSSDESK_VERSION is injected by apps/desktop/xmake/targets.lua for the two
// translation units that consume the application version.
#ifndef CROSSDESK_VERSION
#define CROSSDESK_VERSION "0.0.0"
#endif

namespace crossdesk {

inline std::string VersionLabel() {
    return std::string(CROSSDESK_VERSION) + " (" + CROSSDESK_BUILD_NUMBER + ")";
}

}  // namespace crossdesk
