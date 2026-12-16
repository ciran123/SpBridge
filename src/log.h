#pragma once

#include <string>

#include "backlane/sdk/backlane_sdk.h"

namespace spbridge {

// Logging: every line goes to %LOCALAPPDATA%\SpLuaBridge\sp_bridge.log and, when the
// Backlane core service is available, also to the host log at INFO level.
void LogInit(const BacklaneCoreServiceV1* core);
void LogShutdown();
void LogLine(const char* format, ...);

// %LOCALAPPDATA%\SpLuaBridge, created on first use. Empty when LOCALAPPDATA is unset.
const std::wstring& DataDirectory();

// %LOCALAPPDATA%\SpLuaBridge\dump
std::wstring DumpDirectory();

std::wstring Utf8ToWide(const std::string& text);
std::string WideToUtf8(const std::wstring& text);

// Renames `path` to `path.1` (replacing an older `.1`) when it exceeds max_bytes.
void RotateLogIfLarge(const std::wstring& path, unsigned long long max_bytes);

}  // namespace spbridge
