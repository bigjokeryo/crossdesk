// Copyright (c) 2026 CrossDesk
//
// Per-delivery desktop build number, shown next to the version in the status
// bar and the startup log so two builds of the same 1.7.8 can be told apart
// without comparing file timestamps.
//
// Bump it with `python scripts/version.py bump desktop build` (or
// `set desktop X.Y.Z --build 00042`) after changing client code.

#pragma once

#define CROSSDESK_BUILD_NUMBER "00002"
