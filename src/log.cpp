#include "src/log.h"

#include <Windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace spbridge {
namespace {

std::mutex g_log_mutex;
const BacklaneCoreServiceV1* g_core = nullptr;
HANDLE g_log_file = INVALID_HANDLE_VALUE;
std::wstring g_data_directory;
bool g_data_directory_ready = false;

constexpr unsigned long long kMaxLogBytes = 1024ULL * 1024ULL;  // 1 MiB
constexpr unsigned long long kRotateCheckMask = 63;            // check size every 64 lines
unsigned long long g_lines_since_size_check = 0;

// Consecutive identical messages inside 1 s are collapsed into one counter.
std::string g_last_message;
DWORD g_last_message_tick = 0;
unsigned g_repeat_count = 0;

std::wstring BuildDataDirectory() {
    wchar_t buffer[MAX_PATH * 2]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, static_cast<DWORD>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer)) return {};
    std::wstring path(buffer, length);
    path += L"\\SpLuaBridge";
    CreateDirectoryW(path.c_str(), nullptr);
    return path;
}

bool FileAtLeast(const std::wstring& path, unsigned long long limit) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
    const unsigned long long size =
        (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    return size >= limit;
}

void EnsureLogFileLocked() {
    if (g_log_file != INVALID_HANDLE_VALUE) return;
    if (!g_data_directory_ready) {
        g_data_directory = BuildDataDirectory();
        g_data_directory_ready = true;
    }
    if (g_data_directory.empty()) return;
    const std::wstring file = g_data_directory + L"\\sp_bridge.log";
    if (FileAtLeast(file, kMaxLogBytes)) {
        const std::wstring backup = file + L".1";
        DeleteFileW(backup.c_str());
        MoveFileExW(file.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    g_log_file = CreateFileW(file.c_str(), FILE_APPEND_DATA,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

void WriteLogLineLocked(const char* line, int written) {
    if (g_log_file != INVALID_HANDLE_VALUE) {
        DWORD ignored = 0;
        WriteFile(g_log_file, line, static_cast<DWORD>(written), &ignored, nullptr);
        FlushFileBuffers(g_log_file);
    }
}

void FormatLogLine(char* out, size_t size, const SYSTEMTIME& now, const char* message) {
    std::snprintf(out, size, "%04u-%02u-%02u %02u:%02u:%02u.%03u  %s\r\n", now.wYear, now.wMonth,
                  now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, message);
}

}  // namespace

void LogInit(const BacklaneCoreServiceV1* core) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_core = core;
    EnsureLogFileLocked();
}

void LogShutdown() {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file != INVALID_HANDLE_VALUE) {
        CloseHandle(g_log_file);
        g_log_file = INVALID_HANDLE_VALUE;
    }
    g_core = nullptr;
}

void LogLine(const char* format, ...) {
    char message[2048]{};
    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof(message), format, args);
    va_end(args);

    const DWORD now_tick = GetTickCount();
    {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        if (g_last_message == message && now_tick - g_last_message_tick < 1000) {
            ++g_repeat_count;
            g_last_message_tick = now_tick;
            return;
        }
        SYSTEMTIME now{};
        GetLocalTime(&now);
        char line[2304]{};
        if (g_repeat_count > 0) {
            char repeated[2304]{};
            std::snprintf(repeated, sizeof(repeated), "  (previous message repeated %u more time%s)",
                          g_repeat_count, g_repeat_count == 1 ? "" : "s");
            FormatLogLine(line, sizeof(line), now, repeated);
            WriteLogLineLocked(line, static_cast<int>(std::strlen(line)));
            g_repeat_count = 0;
        }
        const int written = std::snprintf(
            line, sizeof(line), "%04u-%02u-%02u %02u:%02u:%02u.%03u  %s\r\n", now.wYear, now.wMonth,
            now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, message);
        if (written > 0) {
            EnsureLogFileLocked();
            WriteLogLineLocked(line, written);
            if ((++g_lines_since_size_check & kRotateCheckMask) == 0) {
                const std::wstring& dir = g_data_directory;
                if (!dir.empty()) {
                    const std::wstring file = dir + L"\\sp_bridge.log";
                    if (FileAtLeast(file, kMaxLogBytes)) {
                        if (g_log_file != INVALID_HANDLE_VALUE) {
                            CloseHandle(g_log_file);
                            g_log_file = INVALID_HANDLE_VALUE;
                        }
                        const std::wstring backup = file + L".1";
                        DeleteFileW(backup.c_str());
                        MoveFileExW(file.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING);
                        EnsureLogFileLocked();
                    }
                }
            }
        }
        g_last_message = message;
        g_last_message_tick = now_tick;
    }
    if (g_core != nullptr && g_core->log != nullptr) {
        g_core->log(g_core->user, BACKLANE_CORE_LOG_LEVEL_V1_INFO,
                    BacklaneStringViewV1{message, std::char_traits<char>::length(message)});
    }
}

void RotateLogIfLarge(const std::wstring& path, unsigned long long max_bytes) {
    if (path.empty() || !FileAtLeast(path, max_bytes)) return;
    const std::wstring backup = path + L".1";
    DeleteFileW(backup.c_str());
    MoveFileExW(path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING);
}

const std::wstring& DataDirectory() {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (!g_data_directory_ready) {
        g_data_directory = BuildDataDirectory();
        g_data_directory_ready = true;
    }
    return g_data_directory;
}

std::wstring DumpDirectory() {
    std::wstring path = DataDirectory();
    if (path.empty()) return path;
    path += L"\\dump";
    CreateDirectoryW(path.c_str(), nullptr);
    return path;
}

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring wide(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
    return wide;
}

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (length <= 0) return {};
    std::string utf8(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), length,
                        nullptr, nullptr);
    return utf8;
}

}  // namespace spbridge
