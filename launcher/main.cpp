// GameHelper: main window drawn with GDI+ following the CabbirdLauncher 1.2.1
// main page layout (light theme, segmented mode bar, path cards, switches, process
// overview and bottom-right launch button).
#include <Windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl_core.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <cwctype>

namespace {

using namespace Gdiplus;

constexpr UINT WM_APP_STATUS = WM_APP + 1;
constexpr UINT WM_APP_DONE = WM_APP + 2;
constexpr UINT WM_APP_AUTO = WM_APP + 3;
constexpr UINT_PTR IDT_REFRESH = 1;
constexpr int ID_START = 1001;
constexpr int ID_INJECT = 1002;
constexpr int CAPTION_HEIGHT = 64;
constexpr int CARD_TOP = 150;
constexpr wchar_t kAppVersion[] = L"1.0.2";

enum class Mode { Launch, Settings };

enum class LaunchChoice { Auto = 0, Launcher = 1, Direct = 2 };

enum class Hotspot {
    None,
    TabLaunch,
    TabSettings,
    Minimize,
    Close,
    ChoiceAuto,
    ChoiceLauncher,
    ChoiceDirect,
    BrowseLauncher,
    BrowseGame,
    ToggleAuto,
    ToggleOpenUi,
    ToggleCloseAfter,
    Refresh,
    Primary,
    Inject,
    WaitMinus,
    WaitPlus,
    PostMinus,
    PostPlus,
    Hotkey,
    OpenIni,
    Reset,
};

struct Config {
    bool auto_detect = true;
    bool open_ui = true;
    bool close_after = false;
    LaunchChoice choice = LaunchChoice::Auto;
    std::wstring target = L"TARGET_PROCESS.exe";
    std::wstring runtime = L".";
    std::wstring dll = L"Backlane.Core.dll";
    std::wstring game;
    std::wstring launcher;
    std::wstring launcher_args;
    int click_x = -1;
    int click_y = -1;
    double click_ratio_x = -1.0;
    double click_ratio_y = -1.0;
    int search_depth = 2;
    int wait_seconds = 30;
    int post_seconds = 8;
    int start_timeout = 180;
    unsigned int toggle = 0x2D;
    std::vector<std::wstring> keywords;
};

struct Layout {
    RECT tabs[2]{};
    RECT choices[3]{};
    RECT chip{};
    RECT minimize{};
    RECT close{};
    RECT card{};
    RECT launcherBox{};
    RECT browseLauncher{};
    RECT gameBox{};
    RECT browseGame{};
    RECT toggleAuto{};
    RECT toggleOpenUi{};
    RECT toggleCloseAfter{};
    RECT refresh{};
    RECT primary{};
    // Settings page
    RECT waitMinus{};
    RECT waitPlus{};
    RECT postMinus{};
    RECT postPlus{};
    RECT hotkey{};
    RECT openIni{};
    RECT inject{};
    RECT reset{};
};

struct WindowInfo {
    DWORD pid{};
    HWND hwnd{};
};

struct ProcessState {
    DWORD pid{};
    std::wstring name;
    std::wstring path;
    std::wstring dll;
};

HWND g_hwnd = nullptr;
HICON g_icon = nullptr;
ULONG_PTR g_gdiplus_token = 0;
Config g_config;
Layout g_layout;
std::vector<std::pair<Hotspot, RECT>> g_hotspots;
Hotspot g_hover = Hotspot::None;
Hotspot g_pressed = Hotspot::None;
Mode g_mode = Mode::Launch;
bool g_busy = false;
bool g_capture_hotkey = false;
bool g_no_elevate = false;
bool g_show_error = false;
bool g_from_elevation = false;
bool g_tracking_mouse = false;
bool g_log_enabled = false;
bool g_attached = false;
int g_auto_action = 0;
bool g_dragging = false;
POINT g_drag_cursor{};
POINT g_drag_window{};
std::wstring g_ini_path;
std::wstring g_log_path;
std::wstring g_last_status;
bool g_status_is_error = false;
bool g_status_is_success = false;
std::vector<std::wstring> g_log_lines;
ProcessState g_process;
std::vector<WindowInfo> g_windows;

RECT Rect(int x, int y, int w, int h) {
    return {x, y, x + w, y + h};
}

RectF ToRectF(const RECT& r) {
    return RectF(static_cast<REAL>(r.left), static_cast<REAL>(r.top),
                 static_cast<REAL>(r.right - r.left), static_cast<REAL>(r.bottom - r.top));
}

bool PtIn(const RECT& r, POINT p) {
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L".";
    std::wstring full(path, n);
    const size_t pos = full.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"." : full.substr(0, pos);
}

std::wstring Join(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) return name;
    if (!name.empty() && (name[0] == L'\\' || name[0] == L'/')) return dir + name;
    return dir + L"\\" + name;
}

std::wstring ParentDir(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"." : path.substr(0, pos);
}

std::wstring ResolvePath(const std::wstring& value, const std::wstring& base) {
    if (value.empty()) return value;
    if (value.size() > 1 && value[1] == L':') return value;
    if (value[0] == L'\\' || value[0] == L'/') return value;
    return Join(base, value);
}

std::wstring Quote(const std::wstring& text) {
    return L"\"" + text + L"\"";
}

void InitPaths() {
    g_ini_path = Join(ExeDir(), L"GameHelper.ini");
    g_log_path = Join(ExeDir(), L"GameHelper.log");
}

void Log(const std::wstring& text) {
    if (!g_log_enabled) return;
    OutputDebugStringW((L"[launcher] " + text + L"\n").c_str());
    FILE* file = nullptr;
    if (_wfopen_s(&file, g_log_path.c_str(), L"a") != 0 || file == nullptr) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char prefix[64]{};
    std::snprintf(prefix, sizeof(prefix), "%02d:%02d:%02d ", st.wHour, st.wMinute, st.wSecond);
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                      nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) {
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                            &utf8[0], n, nullptr, nullptr);
    }
    std::fwrite(prefix, 1, std::strlen(prefix), file);
    std::fwrite(utf8.data(), 1, utf8.size(), file);
    std::fwrite("\n", 1, 1, file);
    std::fclose(file);
}

void PostStatus(const std::wstring& text) {
    Log(text);
    if (g_hwnd != nullptr) {
        PostMessageW(g_hwnd, WM_APP_STATUS, 0,
                     reinterpret_cast<LPARAM>(new std::wstring(text)));
    }
}

void PostStatusNoLog(const std::wstring& text) {
    if (g_hwnd != nullptr) {
        PostMessageW(g_hwnd, WM_APP_STATUS, 0,
                     reinterpret_cast<LPARAM>(new std::wstring(text)));
    }
}

void HandleStatus(const std::wstring& text) {
    g_last_status = text;
    auto has_any = [&text](std::initializer_list<const wchar_t*> words) {
        for (const wchar_t* word : words) {
            if (text.find(word) != std::wstring::npos) return true;
        }
        return false;
    };
    g_status_is_error = has_any({L"失败", L"未找到", L"未发现", L"未配置", L"未在",
                                 L"超时", L"取消", L"无法", L"需要管理员"});
    g_status_is_success = has_any({L"成功", L"已发送", L"已点击", L"已启动", L"刷新完成"});
    g_log_lines.push_back(text);
    if (g_log_lines.size() > 200) {
        g_log_lines.erase(g_log_lines.begin(), g_log_lines.end() - 200);
    }
    if (g_hwnd != nullptr) InvalidateRect(g_hwnd, nullptr, FALSE);
}

void ParseCommandLine() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) return;
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--no-elevate") g_no_elevate = true;
        else if (arg == L"--show-error") g_show_error = true;
        else if (arg == L"--elevated") g_from_elevation = true;
        else if (arg == L"--action=start") g_auto_action = ID_START;
        else if (arg == L"--action=inject") g_auto_action = ID_INJECT;
    }
    LocalFree(argv);
}

bool IsElevated() {
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID sid = nullptr;
    if (!AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                  DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &sid)) {
        return false;
    }
    BOOL member = FALSE;
    CheckTokenMembership(nullptr, sid, &member);
    FreeSid(sid);
    return member != FALSE;
}

bool EnsureElevated(int mode) {
    if (g_no_elevate || IsElevated()) return true;
    if (g_from_elevation) {
        PostStatus(L"需要管理员权限，请右键以管理员身份运行启动器。");
        return false;
    }
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring params = mode == ID_START ? L"--action=start --elevated"
                                           : L"--action=inject --elevated";
    if (g_show_error) params += L" --show-error";
    const std::wstring workdir = ExeDir();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = params.c_str();
    sei.lpDirectory = workdir.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        if (GetLastError() == ERROR_CANCELLED) {
            PostStatus(L"已取消管理员授权，无法继续；请重新点击并允许 UAC 提权。");
        } else {
            PostStatus(L"提权失败，请右键以管理员身份运行启动器。");
        }
        return false;
    }
    PostStatus(L"已以管理员身份重新启动，正在继续执行...");
    // The elevated instance receives --action=<mode> and runs the same operation
    // immediately, so this non-elevated window can close itself.
    if (g_hwnd != nullptr) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    return false;
}

std::wstring IniString(const wchar_t* key, const wchar_t* fallback) {
    wchar_t buf[2048]{};
    const DWORD n = GetPrivateProfileStringW(L"General", key, fallback, buf,
                                             static_cast<DWORD>(std::size(buf)),
                                             g_ini_path.c_str());
    return std::wstring(buf, n);
}

int IniInt(const wchar_t* key, int fallback) {
    return static_cast<int>(GetPrivateProfileIntW(L"General", key, fallback,
                                                  g_ini_path.c_str()));
}

double IniDouble(const wchar_t* key, double fallback) {
    const std::wstring value = IniString(key, L"");
    if (value.empty()) return fallback;
    wchar_t* end = nullptr;
    const double parsed = wcstod(value.c_str(), &end);
    if (end == value.c_str()) return fallback;
    return parsed;
}

unsigned int IniHex(const wchar_t* key, unsigned int fallback) {
    const std::wstring value = IniString(key, L"");
    if (value.empty()) return fallback;
    return static_cast<unsigned int>(wcstoul(value.c_str(), nullptr, 0));
}

void WriteIniString(const wchar_t* key, const std::wstring& value) {
    WritePrivateProfileStringW(L"General", key, value.c_str(), g_ini_path.c_str());
}

void WriteIniInt(const wchar_t* key, int value) {
    wchar_t buf[32]{};
    swprintf_s(buf, L"%d", value);
    WritePrivateProfileStringW(L"General", key, buf, g_ini_path.c_str());
}

void WriteIniBool(const wchar_t* key, bool value) {
    WritePrivateProfileStringW(L"General", key, value ? L"1" : L"0", g_ini_path.c_str());
}

void WriteIniHex(const wchar_t* key, unsigned int value) {
    wchar_t buf[32]{};
    swprintf_s(buf, L"0x%02X", value);
    WritePrivateProfileStringW(L"General", key, buf, g_ini_path.c_str());
}

std::wstring HotkeyName(unsigned int vk) {
    switch (vk) {
        case VK_INSERT: return L"Insert";
        case VK_DELETE: return L"Delete";
        case VK_HOME: return L"Home";
        case VK_END: return L"End";
        case VK_PRIOR: return L"PageUp";
        case VK_NEXT: return L"PageDown";
        case VK_SPACE: return L"Space";
        case VK_ESCAPE: return L"Esc";
        case VK_RETURN: return L"Enter";
        case VK_TAB: return L"Tab";
        case VK_SHIFT: return L"Shift";
        case VK_CONTROL: return L"Ctrl";
        case VK_MENU: return L"Alt";
        default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        wchar_t buf[16]{};
        swprintf_s(buf, L"F%u", vk - VK_F1 + 1);
        return buf;
    }
    if ((vk >= L'0' && vk <= L'9') || (vk >= L'A' && vk <= L'Z')) {
        return std::wstring(1, static_cast<wchar_t>(vk));
    }
    wchar_t buf[16]{};
    swprintf_s(buf, L"0x%02X", vk);
    return buf;
}

std::vector<std::wstring> Split(const std::wstring& text, wchar_t sep) {
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t pos = text.find(sep, start);
        if (pos == std::wstring::npos) {
            out.push_back(text.substr(start));
            break;
        }
        out.push_back(text.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

bool ContainsI(const std::wstring& text, const std::wstring& needle) {
    if (needle.empty()) return false;
    std::wstring la, lb;
    for (wchar_t c : text) la += static_cast<wchar_t>(towlower(c));
    for (wchar_t c : needle) lb += static_cast<wchar_t>(towlower(c));
    return la.find(lb) != std::wstring::npos;
}

bool FileExists(const std::wstring& path) {
    return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool GetProcessPath(DWORD pid, std::wstring& path) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (proc == nullptr) return false;
    wchar_t buf[4096]{};
    DWORD size = static_cast<DWORD>(std::size(buf));
    const BOOL ok = QueryFullProcessImageNameW(proc, 0, buf, &size);
    CloseHandle(proc);
    if (!ok) return false;
    path.assign(buf, size);
    return true;
}

std::wstring ProcessName(DWORD pid) {
    std::wstring path;
    if (!GetProcessPath(pid, path)) return L"";
    const size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

DWORD FindProcess(const std::wstring& image) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, image.c_str()) == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

BOOL CALLBACK EnumGameWindows(HWND hwnd, LPARAM) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    wchar_t cls[128]{};
    GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)));
    if (wcscmp(cls, L"UnrealWindow") != 0) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != 0) g_windows.push_back({pid, hwnd});
    return TRUE;
}

struct WindowSearch {
    DWORD pid{};
    HWND hwnd{};
};

BOOL CALLBACK EnumOverlayWindows(HWND hwnd, LPARAM lparam) {
    auto* search = reinterpret_cast<WindowSearch*>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid) return TRUE;
    wchar_t cls[256]{};
    if (GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls))) == 0) return TRUE;
    const std::wstring name(cls);
    const std::wstring suffix = L"PluginPlatformWindow";
    if (name.size() >= suffix.size() &&
        name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
        search->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND FindOverlayWindow(DWORD pid) {
    WindowSearch search{pid, nullptr};
    EnumWindows(EnumOverlayWindows, reinterpret_cast<LPARAM>(&search));
    return search.hwnd;
}

BOOL CALLBACK EnumLauncherWindows(HWND hwnd, LPARAM lparam) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    wchar_t title[256]{};
    if (GetWindowTextW(hwnd, title, static_cast<int>(std::size(title))) == 0) return TRUE;
    if (wcsstr(title, L"白银之城") == nullptr) return TRUE;
    wchar_t cls[128]{};
    GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)));
    if (wcsncmp(cls, L"Qt", 2) != 0) return TRUE;
    RECT rc{};
    GetWindowRect(hwnd, &rc);
    if (rc.right - rc.left <= 500) return TRUE;
    *reinterpret_cast<HWND*>(lparam) = hwnd;
    return FALSE;
}

// The official launcher may be started by a small bootstrap process, so the
// visible Qt window is located by title instead of by launcher pid.
HWND FindLauncherWindow() {
    HWND found = nullptr;
    EnumWindows(EnumLauncherWindows, reinterpret_cast<LPARAM>(&found));
    return found;
}

HWND FindGameWindow(DWORD pid) {
    g_windows.clear();
    EnumWindows(EnumGameWindows, 0);
    for (const auto& win : g_windows) {
        if (win.pid == pid) return win.hwnd;
    }
    return nullptr;
}

DWORD AutoFindProcess(const std::vector<std::wstring>& keywords, std::wstring& name) {
    g_windows.clear();
    EnumWindows(EnumGameWindows, 0);
    if (g_windows.empty()) return 0;
    DWORD best = 0;
    int best_score = -1;
    for (const auto& win : g_windows) {
        std::wstring path;
        GetProcessPath(win.pid, path);
        const std::wstring proc = ProcessName(win.pid);
        int score = 0;
        for (const auto& key : keywords) {
            if (ContainsI(proc, key) || ContainsI(path, key)) score += 2;
        }
        if (ContainsI(proc, L"client") || ContainsI(path, L"shipping")) score += 1;
        if (score > best_score) {
            best_score = score;
            best = win.pid;
            name = proc;
        }
    }
    return best;
}

bool FindFileInTree(const std::wstring& root, const std::wstring& filename,
                    int depth, std::wstring& out) {
    if (root.empty()) return false;
    const std::wstring candidate = Join(root, filename);
    if (FileExists(candidate)) {
        out = candidate;
        return true;
    }
    if (depth <= 0) return false;
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW(Join(root, L"*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return false;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
        if (FindFileInTree(Join(root, fd.cFileName), filename, depth - 1, out)) {
            FindClose(find);
            return true;
        }
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return false;
}

std::wstring FindDllUnder(const std::wstring& root, int depth) {
    if (root.empty()) return L"";
    const std::wstring dirs[] = {root, Join(root, L"runtime")};
    for (const auto& dir : dirs) {
        std::wstring found;
        if (FindFileInTree(dir, L"Backlane.Core.dll", depth, found)) return found;
    }
    return L"";
}

bool IsDirectory(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

void CollectExecutables(const std::wstring& dir, int depth, std::vector<std::wstring>& out) {
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW(Join(dir, L"*.exe").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                out.push_back(Join(dir, fd.cFileName));
            }
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    if (depth <= 0) return;
    find = FindFirstFileW(Join(dir, L"*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
        if (_wcsicmp(fd.cFileName, L"Content") == 0 || _wcsicmp(fd.cFileName, L"Saved") == 0 ||
            _wcsicmp(fd.cFileName, L"Engine") == 0 || _wcsicmp(fd.cFileName, L"Config") == 0) {
            continue;
        }
        CollectExecutables(Join(dir, fd.cFileName), depth - 1, out);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
}

// GamePath may point to an exe or to a game directory; pick the most likely game exe.
std::wstring ResolveGameExe(const std::wstring& path) {
    if (path.empty()) return L"";
    if (!IsDirectory(path)) return FileExists(path) ? path : L"";
    std::vector<std::wstring> exes;
    CollectExecutables(path, 4, exes);
    int best_score = 0;
    std::wstring best;
    for (const auto& exe : exes) {
        const size_t slash = exe.find_last_of(L"\\/");
        const std::wstring name = slash == std::wstring::npos ? exe : exe.substr(slash + 1);
        int score = 0;
        if (ContainsI(name, L"Shipping")) score += 6;
        if (ContainsI(name, L"Client")) score += 3;
        if (ContainsI(name, L"Win64")) score += 2;
        if (ContainsI(exe, L"Binaries\\Win64")) score += 3;
        if (ContainsI(name, L"Launcher")) score -= 6;
        if (ContainsI(name, L"UnrealEditor")) score -= 10;
        if (ContainsI(name, L"CrashReport")) score -= 10;
        if (ContainsI(name, L"Setup")) score -= 8;
        if (ContainsI(name, L"Uninstall")) score -= 10;
        if (score > best_score) {
            best_score = score;
            best = exe;
        }
    }
    return best;
}

bool IsPlaceholderTarget(const std::wstring& target) {
    return target.empty() || target == L"TARGET_PROCESS.exe";
}

DWORD FindPidQuiet(const Config& c, std::wstring* name = nullptr) {
    if (c.auto_detect && IsPlaceholderTarget(c.target)) {
        std::wstring found;
        const DWORD pid = AutoFindProcess(c.keywords, found);
        if (pid != 0) {
            if (name != nullptr) *name = found;
            return pid;
        }
    }
    if (!IsPlaceholderTarget(c.target)) {
        const DWORD pid = FindProcess(c.target);
        if (pid != 0) {
            if (name != nullptr) *name = c.target;
            return pid;
        }
    }
    return 0;
}

void ResolveDllQuiet(Config& c) {
    if (FileExists(c.dll)) return;
    const std::wstring exe_dir = ExeDir();
    std::vector<std::wstring> roots;
    if (!c.runtime.empty()) roots.push_back(c.runtime);
    roots.push_back(exe_dir);
    roots.push_back(ParentDir(exe_dir));
    if (!c.game.empty()) roots.push_back(IsDirectory(c.game) ? c.game : ParentDir(c.game));
    if (!c.launcher.empty()) roots.push_back(ParentDir(c.launcher));
    for (const auto& root : roots) {
        const std::wstring found = FindDllUnder(root, c.search_depth);
        if (!found.empty()) {
            c.dll = found;
            return;
        }
    }
}

Config LoadConfig() {
    Config c;
    const std::wstring base = ExeDir();
    g_log_enabled = IniInt(L"EnableLog", 0) != 0;
    c.auto_detect = IniInt(L"AutoDetect", 1) != 0;
    c.open_ui = IniInt(L"OpenPluginUI", 1) != 0;
    c.close_after = IniInt(L"CloseAfterAttach", 1) != 0;
    const std::wstring mode = IniString(L"LaunchMode", L"auto");
    if (mode == L"launcher") c.choice = LaunchChoice::Launcher;
    else if (mode == L"direct") c.choice = LaunchChoice::Direct;
    else c.choice = LaunchChoice::Auto;
    c.target = IniString(L"TargetProcess", L"TARGET_PROCESS.exe");
    c.runtime = ResolvePath(IniString(L"RuntimeRoot", L"."), base);
    c.dll = ResolvePath(IniString(L"RuntimeDll", L"Backlane.Core.dll"), c.runtime);
    c.game = ResolvePath(IniString(L"GamePath", L""), base);
    c.launcher = ResolvePath(IniString(L"LauncherPath", L""), base);
    c.launcher_args = IniString(L"LauncherArgs", L"");
    c.click_x = IniInt(L"LauncherClickX", -1);
    c.click_y = IniInt(L"LauncherClickY", -1);
    c.click_ratio_x = IniDouble(L"LauncherClickRatioX", -1.0);
    c.click_ratio_y = IniDouble(L"LauncherClickRatioY", -1.0);
    c.search_depth = IniInt(L"RuntimeSearchDepth", 2);
    c.wait_seconds = IniInt(L"LoadWaitSeconds", 30);
    c.post_seconds = IniInt(L"PostInjectSeconds", 8);
    c.start_timeout = IniInt(L"StartTimeoutSeconds", 180);
    c.toggle = IniHex(L"ToggleKey", 0x2D);
    c.keywords = Split(IniString(L"ProcessKeywords", L"Client,Shipping,Win64"), L',');
    return c;
}

DWORD StartProcess(const std::wstring& path, const std::wstring& args) {
    if (path.empty()) return 0;
    std::wstring cmd = Quote(path);
    if (!args.empty()) cmd += L" " + args;
    std::vector<wchar_t> buffer(cmd.begin(), cmd.end());
    buffer.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const std::wstring workdir = ParentDir(path);
    const BOOL ok = CreateProcessW(nullptr, buffer.data(), nullptr, nullptr, FALSE,
                                   0, nullptr, workdir.c_str(), &si, &pi);
    if (!ok) {
        PostStatus(L"启动失败（错误码 " + std::to_wstring(GetLastError()) + L"）: " + path);
        return 0;
    }
    PostStatus(L"已启动: " + path);
    CloseHandle(pi.hThread);
    const DWORD pid = pi.dwProcessId;
    CloseHandle(pi.hProcess);
    return pid;
}

// Posts a key press directly to the overlay host window instead of injecting a
// system-wide synthetic key event. The overlay records WM_KEYDOWN/WM_KEYUP in its
// window procedure, so no SendInput/keybd_event trace is produced.
void PostKeyToWindow(HWND window, unsigned int vk) {
    if (window == nullptr) return;
    const LPARAM scan = static_cast<LPARAM>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) & 0xFF);
    const LPARAM down = 1 | (scan << 16);
    const LPARAM up = 1 | (scan << 16) | (1LL << 30) | (1LL << 31);
    PostMessageW(window, WM_KEYDOWN, static_cast<WPARAM>(vk), down);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    PostMessageW(window, WM_KEYUP, static_cast<WPARAM>(vk), up);
}

void ClickScreen(int x, int y) {
    SetCursorPos(x, y);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
}

void ClickClient(HWND hwnd, int x, int y) {
    POINT origin{0, 0};
    ClientToScreen(hwnd, &origin);
    ClickScreen(origin.x + x, origin.y + y);
}

std::wstring WidenUtf8(const std::string& text) {
    if (text.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                      nullptr, 0);
    if (n <= 0) return L"";
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &out[0], n);
    return out;
}

std::wstring FindInjector(const std::wstring& dll) {
    const std::wstring exe_dir = ExeDir();
    const std::wstring dll_dir = ParentDir(dll);
    const std::wstring candidates[] = {
        Join(exe_dir, L"runtime-loader.exe"),
        Join(ParentDir(exe_dir), L"runtime-loader.exe"),
        Join(dll_dir, L"runtime-loader.exe"),
        Join(ParentDir(dll_dir), L"runtime-loader.exe"),
    };
    for (const auto& candidate : candidates) {
        if (FileExists(candidate)) return candidate;
    }
    return L"";
}

bool RunAndCapture(const std::wstring& exe, const std::wstring& args, std::string& output,
                   DWORD& exit_code, DWORD timeout_ms) {
    output.clear();
    exit_code = 0xFFFFFFFF;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) return false;
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = Quote(exe);
    if (!args.empty()) cmd += L" " + args;
    std::vector<wchar_t> buffer(cmd.begin(), cmd.end());
    buffer.push_back(L'\0');
    const BOOL ok = CreateProcessW(nullptr, buffer.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(write_pipe);
    if (!ok) {
        CloseHandle(read_pipe);
        return false;
    }
    const ULONGLONG started = GetTickCount64();
    char chunk[512];
    bool timed_out = false;
    for (;;) {
        DWORD available = 0;
        while (PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &available, nullptr) && available > 0) {
            DWORD read = 0;
            if (!ReadFile(read_pipe, chunk, sizeof(chunk), &read, nullptr) || read == 0) break;
            output.append(chunk, read);
        }
        if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) break;
        if (GetTickCount64() - started > timeout_ms) {
            timed_out = true;
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 3000);
            break;
        }
    }
    for (;;) {
        DWORD available = 0;
        if (!PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &available, nullptr) || available == 0) {
            break;
        }
        DWORD read = 0;
        if (!ReadFile(read_pipe, chunk, sizeof(chunk), &read, nullptr) || read == 0) break;
        output.append(chunk, read);
    }
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(read_pipe);
    return !timed_out;
}

// Runs the bundled manual-map loader (runtime-loader.exe). ACE blocks plain
// VirtualAllocEx + CreateRemoteThread injection, while manual mapping works.
bool InjectWithTool(DWORD pid, const std::wstring& dll, const std::wstring& injector,
                    std::wstring& detail) {
    const std::wstring dll_dir = ParentDir(dll);
    const std::wstring injector_dir = ParentDir(injector);
    // Keep the loader command line minimal when it can resolve the core DLL
    // relative to itself (no paths exposed in the child command line).
    const bool default_core_matches =
        _wcsicmp(dll.c_str(), Join(Join(injector_dir, L"runtime"), L"Backlane.Core.dll").c_str()) == 0 ||
        _wcsicmp(dll.c_str(), Join(injector_dir, L"Backlane.Core.dll").c_str()) == 0;
    std::wstring args = L"--pid " + std::to_wstring(pid) + L" --delivery hijack --timeout 60";
    if (!default_core_matches) {
        args += L" --core " + Quote(dll) +
                L" --runtime-root " + Quote(dll_dir) +
                L" --logs " + Quote(Join(dll_dir, L"logs"));
    }
    std::string raw;
    DWORD exit_code = 1;
    if (!RunAndCapture(injector, args, raw, exit_code, 90000)) {
        detail = L"runtime-loader.exe 执行失败或超时";
        return false;
    }
    const std::wstring text = WidenUtf8(raw);
    std::wstring error_line;
    std::wstring message_line;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t end = text.find(L'\n', start);
        std::wstring line = text.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ' || line.back() == L'\t')) {
            line.pop_back();
        }
        if (line.rfind(L"error=", 0) == 0) error_line = line;
        else if (line.rfind(L"message=", 0) == 0) message_line = line.substr(8);
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    detail = message_line;
    if (!error_line.empty()) {
        if (!detail.empty()) detail += L" | ";
        detail += error_line;
    }
    if (detail.empty()) detail = L"exit=" + std::to_wstring(exit_code);
    return exit_code == 0 && error_line.rfind(L"error=none", 0) == 0;
}

bool InjectDll(DWORD pid, const std::wstring& dll, std::wstring& detail) {
    const std::wstring injector = FindInjector(dll);
    if (!injector.empty()) {
        Log(L"使用注入器: " + injector);
        return InjectWithTool(pid, dll, injector, detail);
    }
    Log(L"未找到 runtime-loader.exe，回退到 LoadLibrary 注入");
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                              PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                              FALSE, pid);
    if (proc == nullptr) {
        detail = L"OpenProcess failed (" + std::to_wstring(GetLastError()) + L")";
        return false;
    }
    const size_t bytes = (dll.size() + 1) * sizeof(wchar_t);
    LPVOID remote = VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote == nullptr) {
        const DWORD err = GetLastError();
        detail = L"VirtualAllocEx failed (" + std::to_wstring(err) + L")";
        CloseHandle(proc);
        return false;
    }
    if (!WriteProcessMemory(proc, remote, dll.c_str(), bytes, nullptr)) {
        detail = L"WriteProcessMemory failed (" + std::to_wstring(GetLastError()) + L")";
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        CloseHandle(proc);
        return false;
    }
    FARPROC load = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    if (load == nullptr) {
        detail = L"GetProcAddress(LoadLibraryW) failed";
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        CloseHandle(proc);
        return false;
    }
    HANDLE thread = CreateRemoteThread(proc, nullptr, 0,
                                       reinterpret_cast<LPTHREAD_START_ROUTINE>(load),
                                       remote, 0, nullptr);
    if (thread == nullptr) {
        detail = L"CreateRemoteThread failed (" + std::to_wstring(GetLastError()) + L")";
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        CloseHandle(proc);
        return false;
    }
    WaitForSingleObject(thread, 30000);
    DWORD code = 0;
    GetExitCodeThread(thread, &code);
    CloseHandle(thread);
    VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    CloseHandle(proc);
    detail = L"LoadLibraryW result=" + std::to_wstring(code);
    return true;
}

bool InjectAndOpen(DWORD pid, const Config& c, int load_seconds, int post_seconds) {
    // The game needs ~30s after its process appears before ACE lets a live attach
    // open the process; injecting earlier fails with access-denied (win32 31).
    if (load_seconds > 0) {
        PostStatus(L"等待游戏加载：剩余 " + std::to_wstring(load_seconds) + L" 秒...");
    }
    for (int remaining = load_seconds - 1; remaining > 0; --remaining) {
        if (remaining % 5 == 0) {
            PostStatusNoLog(L"等待游戏加载：剩余 " + std::to_wstring(remaining) + L" 秒...");
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    if (load_seconds > 0) std::this_thread::sleep_for(std::chrono::seconds(1));
    PostStatus(L"正在注入运行时 DLL...");
    std::wstring detail;
    if (!InjectDll(pid, c.dll, detail)) {
        std::wstring message = L"注入失败: " + detail;
        if (detail.find(L"access-denied") != std::wstring::npos ||
            detail.find(L"could not be inspected") != std::wstring::npos ||
            detail.find(L"could not be opened") != std::wstring::npos ||
            detail.find(L"allocation-failure") != std::wstring::npos ||
            detail.find(L"timeout") != std::wstring::npos) {
            message += L"（若游戏刚启动，请等其完全进入后再点“一键注入”，或增大“等待游戏加载”秒数）";
        }
        PostStatus(message);
        if (g_show_error) MessageBoxW(nullptr, detail.c_str(), L"GameHelper", MB_ICONERROR);
        return false;
    }
    PostStatus(L"注入成功: " + detail);
    std::this_thread::sleep_for(std::chrono::seconds(c.open_ui ? post_seconds : 1));
    if (!c.open_ui) {
        PostStatus(L"已按设置跳过自动打开界面。");
        return true;
    }
    HWND window = FindGameWindow(pid);
    if (window == nullptr) {
        PostStatus(L"未找到游戏窗口，请在游戏内按热键打开界面。");
        return true;
    }
    SetForegroundWindow(window);
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    // The overlay host window lives in the game process and records WM_KEYDOWN in
    // its own window procedure. Posting the key there toggles the menu without
    // generating a global synthetic input event.
    HWND overlay = nullptr;
    for (int attempt = 0; attempt < 20 && overlay == nullptr; ++attempt) {
        overlay = FindOverlayWindow(pid);
        if (overlay == nullptr) std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    if (overlay != nullptr) {
        SetForegroundWindow(window);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        PostKeyToWindow(overlay, c.toggle);
        PostStatus(L"已发送打开界面热键。");
    } else {
        PostStatus(L"未找到界面窗口，请在游戏内按热键打开界面。");
    }
    return true;
}

DWORD WaitForTarget(Config& c, int seconds, std::wstring& name) {
    for (int i = 0; i < seconds; ++i) {
        Sleep(1000);
        const DWORD pid = FindPidQuiet(c, &name);
        if (pid != 0) return pid;
    }
    return 0;
}

DWORD WINAPI Worker(LPVOID param) {
    const int mode = static_cast<int>(reinterpret_cast<INT_PTR>(param));
    if (!EnsureElevated(mode)) {
        if (g_hwnd != nullptr) PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return 0;
    }
    Config c = g_config;
    DWORD pid = 0;
    std::wstring name;
    pid = FindPidQuiet(c, &name);
    if (pid != 0) PostStatus(L"已发现进程: " + name + L" pid=" + std::to_wstring(pid));

    if (mode == ID_INJECT && pid == 0) {
        PostStatus(L"未发现正在运行的游戏进程，请先启动游戏。");
        PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return 0;
    }

    if (mode == ID_START && pid == 0) {
        const bool want_launcher = c.choice == LaunchChoice::Launcher ||
                                   (c.choice == LaunchChoice::Auto && !c.launcher.empty());
        const bool want_game = c.choice == LaunchChoice::Direct ||
                               (c.choice == LaunchChoice::Auto && c.launcher.empty() && !c.game.empty());
        if (want_launcher && !c.launcher.empty()) {
            HWND launcher_window = FindLauncherWindow();
            if (launcher_window == nullptr) {
                const DWORD launcher_pid = StartProcess(c.launcher, c.launcher_args);
                if (launcher_pid == 0) {
                    PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
                    return 0;
                }
                PostStatus(L"等待启动器窗口出现...");
                for (int i = 0; i < 180 && launcher_window == nullptr; ++i) {
                    Sleep(500);
                    launcher_window = FindLauncherWindow();
                }
            } else {
                PostStatus(L"已发现正在运行的启动器窗口。");
            }
            const bool has_ratio = c.click_ratio_x > 0.0 && c.click_ratio_y > 0.0;
            const bool has_point = c.click_x >= 0 && c.click_y >= 0;
            if (launcher_window != nullptr && (has_ratio || has_point)) {
                ShowWindow(launcher_window, SW_RESTORE);
                SetForegroundWindow(launcher_window);
                std::this_thread::sleep_for(std::chrono::milliseconds(1200));
                if (has_ratio) {
                    RECT rc{};
                    GetWindowRect(launcher_window, &rc);
                    const int w = rc.right - rc.left;
                    const int h = rc.bottom - rc.top;
                    ClickScreen(rc.left + static_cast<int>(w * c.click_ratio_x),
                                rc.top + static_cast<int>(h * c.click_ratio_y));
                } else {
                    ClickClient(launcher_window, c.click_x, c.click_y);
                }
                PostStatus(L"已点击启动器“开始游戏”。");
            } else if (launcher_window == nullptr) {
                PostStatus(L"未找到启动器窗口，继续等待游戏进程...");
            }
            PostStatus(L"等待游戏进程出现（最多 " + std::to_wstring(c.start_timeout) + L" 秒）...");
            pid = WaitForTarget(c, c.start_timeout, name);
            if (pid == 0) {
                PostStatus(L"等待超时：已启动启动器，但未发现游戏进程。");
                PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
                return 0;
            }
        } else if (want_game && !c.game.empty()) {
            const std::wstring game_exe = ResolveGameExe(c.game);
            if (game_exe.empty()) {
                PostStatus(L"未在游戏目录中找到可执行文件: " + c.game);
                PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
                return 0;
            }
            if (game_exe != c.game) PostStatus(L"使用游戏程序: " + game_exe);
            if (StartProcess(game_exe, L"") == 0) {
                PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
                return 0;
            }
            PostStatus(L"等待游戏进程出现（最多 " + std::to_wstring(c.start_timeout) + L" 秒）...");
            pid = WaitForTarget(c, c.start_timeout, name);
            if (pid == 0) {
                PostStatus(L"等待超时：已启动游戏，但未发现目标进程。");
                PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
                return 0;
            }
        } else {
            if (c.choice == LaunchChoice::Launcher) {
                PostStatus(L"未配置启动器路径：请点击“启动器路径”右侧按钮选择启动器 exe。");
            } else if (c.choice == LaunchChoice::Direct) {
                PostStatus(L"未配置游戏目录：请点击“游戏目录”右侧按钮选择目录或 exe。");
            } else {
                PostStatus(L"未发现游戏进程：请先手动启动游戏，或设置启动器/游戏目录。");
            }
            PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
            return 0;
        }
        if (pid != 0) PostStatus(L"已发现进程: " + name + L" pid=" + std::to_wstring(pid));
    }

    ResolveDllQuiet(c);
    if (pid == 0) {
        PostStatus(L"未找到目标进程，请检查配置或先启动游戏。");
    } else if (!FileExists(c.dll)) {
        PostStatus(L"未找到 Backlane.Core.dll：请将运行时放到启动器同目录（runtime\\Backlane.Core.dll），"
                   L"或在 GameHelper.ini 设置 RuntimeRoot。当前: " + c.dll);
    } else {
        PostStatus(L"运行时: " + c.dll);
        g_config.dll = c.dll;
        if (InjectAndOpen(pid, c, c.wait_seconds, c.post_seconds)) {
            g_attached = true;
        }
        if (c.close_after && g_attached) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    }
    PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
    return 0;
}

bool RefreshStatus(bool refresh_dll = false) {
    const DWORD old_pid = g_process.pid;
    const std::wstring old_name = g_process.name;
    const std::wstring old_dll = g_process.dll;
    std::wstring name;
    const DWORD pid = FindPidQuiet(g_config, &name);
    g_process.pid = pid;
    g_process.name = name;
    g_process.path.clear();
    if (pid != 0) GetProcessPath(pid, g_process.path);
    if (refresh_dll) {
        ResolveDllQuiet(g_config);
        g_process.dll = g_config.dll;
    }
    return old_pid != g_process.pid || old_name != g_process.name || old_dll != g_process.dll;
}

// ---------------------------------------------------------------------------------------------
// Drawing helpers
// ---------------------------------------------------------------------------------------------

void AddRoundRect(GraphicsPath& path, const RectF& r, REAL radius) {
    radius = std::min(radius, std::min(r.Width, r.Height) / 2.0f);
    path.AddArc(r.X, r.Y, radius * 2.0f, radius * 2.0f, 180.0f, 90.0f);
    path.AddArc(r.GetRight() - radius * 2.0f, r.Y, radius * 2.0f, radius * 2.0f, 270.0f, 90.0f);
    path.AddArc(r.GetRight() - radius * 2.0f, r.GetBottom() - radius * 2.0f,
                radius * 2.0f, radius * 2.0f, 0.0f, 90.0f);
    path.AddArc(r.X, r.GetBottom() - radius * 2.0f, radius * 2.0f, radius * 2.0f, 90.0f, 90.0f);
    path.CloseFigure();
}

void FillRoundRect(Graphics& g, const RectF& r, Brush* brush, Color border,
                   REAL radius = 12.0f, REAL border_width = 1.0f) {
    GraphicsPath path;
    AddRoundRect(path, r, radius);
    g.FillPath(brush, &path);
    if (border_width > 0.0f) {
        Pen pen(border, border_width);
        g.DrawPath(&pen, &path);
    }
}

FontFamily& UiFamily() {
    static FontFamily primary(L"Microsoft YaHei UI");
    static FontFamily fallback(L"Microsoft YaHei");
    return primary.IsAvailable() ? primary : fallback;
}

FontFamily& IconFamily() {
    static FontFamily family(L"Segoe MDL2 Assets");
    return family;
}

void DrawText(Graphics& g, const std::wstring& text, const RectF& r, REAL size, Color color,
              bool bold = false, StringAlignment halign = StringAlignmentNear,
              StringAlignment valign = StringAlignmentCenter, bool ellipsis = false) {
    Font font(&UiFamily(), size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    StringFormat sf;
    sf.SetAlignment(halign);
    sf.SetLineAlignment(valign);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    if (ellipsis) sf.SetTrimming(StringTrimmingEllipsisCharacter);
    SolidBrush brush(color);
    g.DrawString(text.c_str(), -1, &font, r, &sf, &brush);
}

void DrawIconGlyph(Graphics& g, wchar_t glyph, const RectF& r, REAL size, Color color) {
    Font font(&IconFamily(), size, FontStyleRegular, UnitPixel);
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush brush(color);
    const std::wstring text(1, glyph);
    g.DrawString(text.c_str(), -1, &font, r, &sf, &brush);
}

bool IsHot(Hotspot id) { return g_hover == id; }
bool IsPressed(Hotspot id) { return g_pressed == id && g_hover == id; }
bool Enabled(Hotspot id) {
    if (!g_busy) return true;
    return id == Hotspot::Close || id == Hotspot::Minimize || id == Hotspot::TabLaunch ||
           id == Hotspot::TabSettings;
}

// Light "glass chip" button used for icon buttons and secondary actions.
void DrawChip(Graphics& g, Hotspot id, const RECT& rc, bool selected = false,
              REAL radius = 12.0f) {
    const RectF r = ToRectF(rc);
    const bool enabled = Enabled(id);
    const bool hot = IsHot(id) && enabled;
    const bool down = IsPressed(id) && enabled;
    Color fill = selected ? Color(255, 230, 237, 248) : Color(255, 247, 250, 253);
    Color border = selected ? Color(255, 216, 227, 244) : Color(255, 227, 232, 239);
    if (hot) {
        fill = selected ? Color(255, 222, 232, 247) : Color(255, 238, 244, 252);
        border = Color(255, 203, 216, 236);
    }
    if (down) fill = selected ? Color(255, 212, 224, 243) : Color(255, 228, 236, 248);
    if (!enabled) {
        fill = Color(255, 244, 246, 249);
        border = Color(255, 233, 236, 241);
    }
    SolidBrush brush(fill);
    FillRoundRect(g, r, &brush, border, radius);
}

void DrawFolderButton(Graphics& g, Hotspot id, const RECT& rc) {
    DrawChip(g, id, rc, false, 12.0f);
    DrawIconGlyph(g, L'\uE838', ToRectF(rc), 17.0f, Color(255, 60, 68, 80));
}

void DrawIconButton(Graphics& g, Hotspot id, const RECT& rc, wchar_t glyph) {
    DrawChip(g, id, rc, false, 12.0f);
    DrawIconGlyph(g, glyph, ToRectF(rc), 16.0f, Color(255, 48, 56, 70));
}

void DrawTextButton(Graphics& g, Hotspot id, const RECT& rc, const std::wstring& text,
                    REAL radius = 14.0f) {
    DrawChip(g, id, rc, false, radius);
    const bool enabled = Enabled(id);
    DrawText(g, text, ToRectF(rc), 13.0f,
             enabled ? Color(255, 44, 52, 66) : Color(255, 160, 170, 184), true,
             StringAlignmentCenter);
}

void DrawPrimaryButton(Graphics& g, Hotspot id, const RECT& rc, const std::wstring& text,
                       bool play_icon) {
    const RectF r = ToRectF(rc);
    const bool enabled = Enabled(id);
    const bool hot = IsHot(id) && enabled;
    const bool down = IsPressed(id) && enabled;
    Color top = Color(255, 91, 140, 233);
    Color bottom = Color(255, 62, 110, 218);
    if (hot) {
        top = Color(255, 104, 152, 240);
        bottom = Color(255, 72, 120, 226);
    }
    if (down) {
        top = Color(255, 70, 116, 210);
        bottom = Color(255, 52, 96, 198);
    }
    if (!enabled) {
        top = Color(255, 168, 190, 236);
        bottom = Color(255, 148, 174, 228);
    }
    const REAL radius = r.Height / 2.0f;
    GraphicsPath path;
    AddRoundRect(path, r, radius);
    // Soft shadow under the pill.
    GraphicsPath shadow_path;
    AddRoundRect(shadow_path, RectF(r.X, r.Y + 3.0f, r.Width, r.Height), radius);
    SolidBrush shadow(Color(28, 60, 110, 210));
    g.FillPath(&shadow, &shadow_path);
    LinearGradientBrush brush(r, top, bottom, LinearGradientModeVertical);
    g.FillPath(&brush, &path);
    Pen border(Color(255, 186, 208, 246), 1.0f);
    g.DrawPath(&border, &path);

    const Color ink(255, 255, 255, 255);
    if (play_icon) {
        const REAL cy = r.Y + r.Height / 2.0f;
        Font font(&UiFamily(), 15.0f, FontStyleBold, UnitPixel);
        StringFormat sf;
        sf.SetFormatFlags(StringFormatFlagsNoWrap);
        RectF measured;
        g.MeasureString(text.c_str(), -1, &font, RectF(0, 0, 1000, 100), &sf, &measured);
        const REAL gap = 10.0f;
        const REAL icon_w = 12.0f;
        const REAL total = icon_w + gap + measured.Width;
        const REAL start_x = r.X + (r.Width - total) / 2.0f;
        PointF triangle[] = {
            PointF(start_x, cy - 7.0f),
            PointF(start_x, cy + 7.0f),
            PointF(start_x + icon_w, cy),
        };
        Pen pen(ink, 2.0f);
        pen.SetLineJoin(LineJoinRound);
        g.DrawPolygon(&pen, triangle, 3);
        SolidBrush text_brush(ink);
        g.DrawString(text.c_str(), -1, &font,
                     PointF(start_x + icon_w + gap, cy - measured.Height / 2.0f), &text_brush);
    } else {
        DrawText(g, text, r, 15.0f, ink, true, StringAlignmentCenter);
    }
}

void DrawSwitch(Graphics& g, const RECT& rc, bool value, bool enabled) {
    const RectF r = ToRectF(rc);
    const Color track = value ? (enabled ? Color(255, 36, 99, 219) : Color(255, 148, 178, 236))
                              : Color(255, 226, 230, 235);
    SolidBrush brush(track);
    FillRoundRect(g, r, &brush, value ? Color(255, 30, 88, 202) : Color(255, 213, 218, 225),
                  r.Height / 2.0f);
    const REAL diameter = r.Height - 6.0f;
    const REAL x = value ? r.GetRight() - diameter - 3.0f : r.X + 3.0f;
    // Knob shadow + knob.
    SolidBrush shadow(Color(32, 0, 0, 0));
    g.FillEllipse(&shadow, x, r.Y + 4.0f, diameter, diameter);
    SolidBrush knob(Color(255, 255, 255, 255));
    g.FillEllipse(&knob, x, r.Y + 3.0f, diameter, diameter);
}

void DrawBackground(Graphics& g, int width, int height) {
    LinearGradientBrush brush(RectF(0, 0, static_cast<REAL>(width), static_cast<REAL>(height)),
                              Color(255, 248, 249, 251), Color(255, 240, 245, 250),
                              LinearGradientModeVertical);
    g.FillRectangle(&brush, RectF(0, 0, static_cast<REAL>(width), static_cast<REAL>(height)));
}

void DrawTitleBar(Graphics& g) {
    if (g_icon != nullptr) {
        HDC hdc = g.GetHDC();
        DrawIconEx(hdc, 12, 8, g_icon, 48, 48, 0, nullptr, DI_NORMAL);
        g.ReleaseHDC(hdc);
    }
    DrawText(g, L"GameHelper", RectF(72, 8, 360, 48), 23.0f, Color(255, 26, 29, 34), true,
             StringAlignmentNear, StringAlignmentCenter);

    // Minimize
    {
        const RectF r = ToRectF(g_layout.minimize);
        const REAL cx = r.X + r.Width / 2.0f;
        const REAL cy = r.Y + r.Height / 2.0f + 2.0f;
        Pen pen(IsHot(Hotspot::Minimize) ? Color(255, 47, 95, 191) : Color(255, 34, 38, 46), 2.0f);
        g.DrawLine(&pen, PointF(cx - 8.0f, cy), PointF(cx + 8.0f, cy));
    }
    // Close
    {
        const RectF r = ToRectF(g_layout.close);
        const REAL cx = r.X + r.Width / 2.0f;
        const REAL cy = r.Y + r.Height / 2.0f + 2.0f;
        const REAL d = 7.5f;
        Pen pen(IsHot(Hotspot::Close) ? Color(255, 200, 50, 50) : Color(255, 34, 38, 46), 2.0f);
        g.DrawLine(&pen, PointF(cx - d, cy - d), PointF(cx + d, cy + d));
        g.DrawLine(&pen, PointF(cx + d, cy - d), PointF(cx - d, cy + d));
    }
}

void DrawSegmented(Graphics& g, const RECT& track_rc, const wchar_t* const* labels,
                   const Hotspot* ids, int count, int selected) {
    const RectF track = ToRectF(track_rc);
    SolidBrush track_brush(Color(255, 238, 242, 247));
    FillRoundRect(g, track, &track_brush, Color(255, 229, 234, 241), 17.0f);
    const REAL inset = 5.0f;
    const REAL cell_w = (track.Width - inset * 2.0f) / static_cast<REAL>(count);
    for (int i = 0; i < count; ++i) {
        RectF cell(track.X + inset + cell_w * i, track.Y + inset, cell_w, track.Height - inset * 2.0f);
        const bool is_selected = i == selected;
        const bool hot = IsHot(ids[i]) && Enabled(ids[i]);
        if (is_selected) {
            SolidBrush pill(Color(255, 230, 237, 248));
            FillRoundRect(g, cell, &pill, Color(255, 216, 227, 244), 13.0f);
        } else if (hot) {
            SolidBrush hover(Color(255, 233, 238, 245));
            FillRoundRect(g, cell, &hover, Color(255, 225, 232, 241), 13.0f);
        }
        const Color ink = is_selected ? Color(255, 47, 95, 191) : Color(255, 75, 85, 99);
        DrawText(g, labels[i], cell, 14.0f, ink, is_selected, StringAlignmentCenter);
    }
}

void DrawModeBar(Graphics& g) {
    const wchar_t* tab_labels[] = {L"启动", L"设置"};
    const Hotspot tab_ids[] = {Hotspot::TabLaunch, Hotspot::TabSettings};
    DrawSegmented(g, g_layout.tabs[0], tab_labels, tab_ids, 2,
                  g_mode == Mode::Launch ? 0 : 1);

    // The second segmented control mirrors the reference client selector; here it
    // chooses how the launcher starts the game.
    const wchar_t* choice_labels[] = {L"自动", L"启动器", L"直启"};
    const Hotspot choice_ids[] = {Hotspot::ChoiceAuto, Hotspot::ChoiceLauncher,
                                  Hotspot::ChoiceDirect};
    DrawSegmented(g, g_layout.choices[0], choice_labels, choice_ids, 3,
                  static_cast<int>(g_config.choice));

    // Orange version pill (same shape/position as the reference update chip).
    const RectF chip = ToRectF(g_layout.chip);
    SolidBrush chip_brush(Color(255, 245, 172, 65));
    FillRoundRect(g, chip, &chip_brush, Color(255, 236, 158, 46), chip.Height / 2.0f);
    DrawText(g, std::wstring(L"v") + kAppVersion, chip, 13.0f, Color(255, 255, 255, 255), true,
             StringAlignmentCenter);
}

void DrawCard(Graphics& g) {
    const RectF r = ToRectF(g_layout.card);
    // Layered soft shadow.
    for (int i = 3; i >= 1; --i) {
        GraphicsPath shadow_path;
        const REAL grow = static_cast<REAL>(i) * 2.0f;
        AddRoundRect(shadow_path, RectF(r.X - grow * 0.4f, r.Y + grow, r.Width + grow * 0.8f,
                                        r.Height + grow),
                     20.0f + grow);
        SolidBrush shadow(Color(10, 30, 50, 90));
        g.FillPath(&shadow, &shadow_path);
    }
    LinearGradientBrush brush(r, Color(255, 247, 250, 253), Color(255, 242, 246, 251),
                              LinearGradientModeVertical);
    FillRoundRect(g, r, &brush, Color(255, 227, 232, 238), 20.0f);
}

void DrawSectionLabel(Graphics& g, const std::wstring& text, int x, int y) {
    DrawText(g, text, RectF(static_cast<REAL>(x), static_cast<REAL>(y), 400.0f, 20.0f), 13.0f,
             Color(255, 55, 65, 81), true);
}

void DrawPathRow(Graphics& g, const std::wstring& label, const std::wstring& value,
                 const RECT& box, const RECT& browse, Hotspot browse_id,
                 const std::wstring& placeholder, int label_y) {
    DrawSectionLabel(g, label, box.left, label_y);
    const RectF r = ToRectF(box);
    SolidBrush fill(Color(255, 229, 233, 238));
    FillRoundRect(g, r, &fill, Color(255, 219, 224, 231), 13.0f);
    const bool empty = value.empty();
    DrawText(g, empty ? placeholder : value,
             RectF(r.X + 16.0f, r.Y, r.Width - 32.0f, r.Height), 13.5f,
             empty ? Color(255, 107, 118, 136) : Color(255, 31, 35, 41), false,
             StringAlignmentNear, StringAlignmentCenter, true);
    DrawFolderButton(g, browse_id, browse);
}

void DrawToggleRow(Graphics& g, const std::wstring& label, const RECT& toggle_rc, bool value,
                   int y, int left) {
    DrawText(g, label, RectF(static_cast<REAL>(left), static_cast<REAL>(y), 520.0f, 36.0f),
             13.5f, Color(255, 55, 65, 81), false);
    DrawSwitch(g, toggle_rc, value, !g_busy);
}

void DrawLaunchMode(Graphics& g) {
    const int left = g_layout.card.left + 20;
    const int right = g_layout.card.right - 20;
    const int label_x = left;

    DrawPathRow(g, L"启动器路径", g_config.launcher, g_layout.launcherBox,
                g_layout.browseLauncher, Hotspot::BrowseLauncher,
                L"未选择（可留空，仅附加已运行的游戏）", g_layout.card.top + 14);
    DrawPathRow(g, L"游戏目录", g_config.game, g_layout.gameBox, g_layout.browseGame,
                Hotspot::BrowseGame, L"未选择（使用自动探测）", g_layout.card.top + 102);

    const int row1 = g_layout.card.top + 196;
    DrawToggleRow(g, L"自动探测游戏进程", g_layout.toggleAuto, g_config.auto_detect, row1, left);
    DrawToggleRow(g, L"注入后自动打开插件界面", g_layout.toggleOpenUi, g_config.open_ui,
                  row1 + 48, left);
    DrawToggleRow(g, L"完成后关闭启动器", g_layout.toggleCloseAfter, g_config.close_after,
                  row1 + 96, left);

    // Divider
    const int divider_y = row1 + 160;
    Pen separator(Color(255, 220, 225, 231), 1.0f);
    g.DrawLine(&separator, PointF(static_cast<REAL>(left), static_cast<REAL>(divider_y)),
               PointF(static_cast<REAL>(right), static_cast<REAL>(divider_y)));

    // Process overview
    const int process_y = divider_y + 34;
    DrawText(g, L"游戏进程", RectF(static_cast<REAL>(label_x), static_cast<REAL>(process_y), 200.0f, 20.0f),
             13.0f, Color(255, 31, 41, 55), true);
    std::wstring status;
    Color status_ink(255, 107, 114, 128);
    if (g_busy) {
        status = g_last_status;
        status_ink = Color(255, 47, 95, 191);
    } else if (g_attached && g_process.pid != 0) {
        status = L"已附加 " + g_process.name + L"（PID " + std::to_wstring(g_process.pid) + L"）";
        status_ink = Color(255, 31, 120, 80);
    } else if (g_process.pid != 0) {
        status = L"已发现 " + g_process.name + L"（PID " + std::to_wstring(g_process.pid) + L"）";
        status_ink = Color(255, 31, 41, 55);
    } else if (g_status_is_error && !g_last_status.empty()) {
        status = g_last_status;
        status_ink = Color(255, 190, 50, 50);
    } else if (g_status_is_success && !g_last_status.empty()) {
        status = g_last_status;
        status_ink = Color(255, 31, 120, 80);
    } else {
        status = L"未找到正在运行的游戏进程";
        status_ink = Color(255, 107, 114, 128);
    }
    DrawText(g, status,
             RectF(static_cast<REAL>(label_x), static_cast<REAL>(process_y + 28),
                   static_cast<REAL>(right - left - 70), 24.0f),
             13.0f, status_ink, false, StringAlignmentNear, StringAlignmentCenter, true);
    DrawIconButton(g, Hotspot::Refresh, g_layout.refresh, L'\uE72C');

    DrawPrimaryButton(g, Hotspot::Primary, g_layout.primary,
                      g_busy ? L"处理中…" : L"启动并附加", !g_busy);
}

void DrawNumberRow(Graphics& g, const std::wstring& label, int value, const RECT& minus,
                   const RECT& plus, int y, int left, Hotspot minus_id, Hotspot plus_id) {
    DrawText(g, label, RectF(static_cast<REAL>(left), static_cast<REAL>(y), 420.0f, 36.0f), 13.5f,
             Color(255, 55, 65, 81));
    DrawTextButton(g, minus_id, minus, L"−", 12.0f);
    DrawTextButton(g, plus_id, plus, L"+", 12.0f);
    DrawText(g, std::to_wstring(value),
             RectF(static_cast<REAL>(minus.right), static_cast<REAL>(y),
                   static_cast<REAL>(plus.left - minus.right), 36.0f),
             13.5f, Color(255, 47, 95, 191), true, StringAlignmentCenter);
}

void DrawSettingsMode(Graphics& g) {
    const int left = g_layout.card.left + 20;
    const int right = g_layout.card.right - 20;
    const int top = g_layout.card.top + 16;

    DrawText(g, L"启动设置", RectF(static_cast<REAL>(left), static_cast<REAL>(top), 200.0f, 22.0f),
             14.0f, Color(255, 47, 95, 191), true);

    int y = top + 34;
    DrawToggleRow(g, L"自动探测游戏进程", g_layout.toggleAuto, g_config.auto_detect, y, left);
    y += 46;
    DrawToggleRow(g, L"注入后自动打开插件界面", g_layout.toggleOpenUi, g_config.open_ui, y, left);
    y += 46;
    DrawToggleRow(g, L"完成后关闭启动器", g_layout.toggleCloseAfter, g_config.close_after, y, left);
    y += 48;

    DrawNumberRow(g, L"等待游戏加载（秒）", g_config.wait_seconds, g_layout.waitMinus,
                  g_layout.waitPlus, y, left, Hotspot::WaitMinus, Hotspot::WaitPlus);
    y += 46;
    DrawNumberRow(g, L"注入后等待（秒）", g_config.post_seconds, g_layout.postMinus,
                  g_layout.postPlus, y, left, Hotspot::PostMinus, Hotspot::PostPlus);
    y += 46;

    DrawText(g, L"插件界面热键", RectF(static_cast<REAL>(left), static_cast<REAL>(y), 420.0f, 38.0f),
             13.5f, Color(255, 55, 65, 81));
    DrawTextButton(g, Hotspot::Hotkey, g_layout.hotkey,
                   g_capture_hotkey ? L"请按键…" : L"热键  " + HotkeyName(g_config.toggle), 12.0f);
    y += 46;

    DrawText(g, L"启动器路径 / 进程关键词", RectF(static_cast<REAL>(left), static_cast<REAL>(y), 420.0f, 38.0f),
             13.5f, Color(255, 55, 65, 81));
    DrawTextButton(g, Hotspot::OpenIni, g_layout.openIni, L"编辑配置文件", 12.0f);
    y += 46;

    DrawTextButton(g, Hotspot::Reset, g_layout.reset, L"恢复默认设置", 12.0f);
    DrawTextButton(g, Hotspot::Inject, g_layout.inject, L"一键注入", 12.0f);

    // Bottom danger notice.
    const RectF notice(static_cast<REAL>(left), static_cast<REAL>(g_layout.card.bottom - 62),
                       static_cast<REAL>(right - left), 42.0f);
    SolidBrush notice_brush(Color(255, 255, 241, 241));
    FillRoundRect(g, notice, &notice_brush, Color(255, 243, 194, 194), 10.0f);
    DrawText(g, L"危险项目：容易封号；高危功能未完全测试，请短时限制性使用。",
             RectF(notice.X + 14.0f, notice.Y, notice.Width - 28.0f, notice.Height), 12.0f,
             Color(255, 180, 35, 35));
}

void ComputeLayout(int width, int height) {
    g_layout = Layout{};
    g_layout.minimize = Rect(width - 100, 0, 50, CAPTION_HEIGHT);
    g_layout.close = Rect(width - 50, 0, 50, CAPTION_HEIGHT);

    g_layout.tabs[0] = Rect(19, 73, 202, 54);
    g_layout.tabs[1] = g_layout.tabs[0];
    g_layout.choices[0] = Rect(233, 73, 230, 54);
    g_layout.choices[1] = g_layout.choices[0];
    g_layout.choices[2] = g_layout.choices[0];
    g_layout.chip = Rect(475, 81, 112, 38);

    g_layout.card = Rect(15, CARD_TOP, width - 30, height - CARD_TOP - 14);

    const int left = g_layout.card.left + 20;
    const int right = g_layout.card.right - 20;

    // Launch page
    g_layout.launcherBox = Rect(left, CARD_TOP + 50, right - left - 56, 32);
    g_layout.browseLauncher = Rect(right - 38, CARD_TOP + 47, 38, 38);
    g_layout.gameBox = Rect(left, CARD_TOP + 138, right - left - 56, 32);
    g_layout.browseGame = Rect(right - 38, CARD_TOP + 135, 38, 38);

    const int row1 = CARD_TOP + 196;
    g_layout.toggleAuto = Rect(right - 52, row1 + 3, 52, 28);
    g_layout.toggleOpenUi = Rect(right - 52, row1 + 51, 52, 28);
    g_layout.toggleCloseAfter = Rect(right - 52, row1 + 99, 52, 28);

    const int divider_y = row1 + 160;
    g_layout.refresh = Rect(right - 38, divider_y + 38, 38, 38);
    g_layout.primary = Rect(width - 21 - 240, height - 39 - 61, 240, 61);

    // Settings page (rows start at sy, 46px apart; number rows at sy+140 and sy+186)
    const int top = CARD_TOP + 16;
    const int sy = top + 34;
    g_layout.waitMinus = Rect(right - 156, sy + 140, 38, 38);
    g_layout.waitPlus = Rect(right - 38, sy + 140, 38, 38);
    g_layout.postMinus = Rect(right - 156, sy + 186, 38, 38);
    g_layout.postPlus = Rect(right - 38, sy + 186, 38, 38);
    g_layout.hotkey = Rect(right - 168, sy + 232, 168, 38);
    g_layout.openIni = Rect(right - 168, sy + 278, 168, 38);
    g_layout.reset = Rect(left, sy + 324, 168, 38);
    g_layout.inject = Rect(left + 180, sy + 324, 120, 38);

    g_hotspots.clear();
    auto add = [](Hotspot id, const RECT& r) { g_hotspots.emplace_back(id, r); };
    add(Hotspot::Minimize, g_layout.minimize);
    add(Hotspot::Close, g_layout.close);
    add(Hotspot::TabLaunch, Rect(24, 78, 96, 44));
    add(Hotspot::TabSettings, Rect(120, 78, 96, 44));
    add(Hotspot::ChoiceAuto, Rect(238, 78, 73, 44));
    add(Hotspot::ChoiceLauncher, Rect(311, 78, 73, 44));
    add(Hotspot::ChoiceDirect, Rect(385, 78, 73, 44));
    if (g_mode == Mode::Launch) {
        add(Hotspot::BrowseLauncher, g_layout.browseLauncher);
        add(Hotspot::BrowseGame, g_layout.browseGame);
        add(Hotspot::ToggleAuto, g_layout.toggleAuto);
        add(Hotspot::ToggleOpenUi, g_layout.toggleOpenUi);
        add(Hotspot::ToggleCloseAfter, g_layout.toggleCloseAfter);
        add(Hotspot::Refresh, g_layout.refresh);
        add(Hotspot::Primary, g_layout.primary);
    } else {
        // Settings page reuses the same toggle hit areas, laid out on its own rows.
        RECT sToggleAuto = Rect(right - 52, sy + 3, 52, 28);
        RECT sToggleOpenUi = Rect(right - 52, sy + 49, 52, 28);
        RECT sToggleCloseAfter = Rect(right - 52, sy + 95, 52, 28);
        g_layout.toggleAuto = sToggleAuto;
        g_layout.toggleOpenUi = sToggleOpenUi;
        g_layout.toggleCloseAfter = sToggleCloseAfter;
        add(Hotspot::ToggleAuto, sToggleAuto);
        add(Hotspot::ToggleOpenUi, sToggleOpenUi);
        add(Hotspot::ToggleCloseAfter, sToggleCloseAfter);
        add(Hotspot::WaitMinus, g_layout.waitMinus);
        add(Hotspot::WaitPlus, g_layout.waitPlus);
        add(Hotspot::PostMinus, g_layout.postMinus);
        add(Hotspot::PostPlus, g_layout.postPlus);
        add(Hotspot::Hotkey, g_layout.hotkey);
        add(Hotspot::OpenIni, g_layout.openIni);
        add(Hotspot::Reset, g_layout.reset);
        add(Hotspot::Inject, g_layout.inject);
    }
}

Hotspot HitTest(POINT p) {
    for (auto it = g_hotspots.rbegin(); it != g_hotspots.rend(); ++it) {
        if (PtIn(it->second, p)) return it->first;
    }
    return Hotspot::None;
}

bool PickFile(HWND owner, const wchar_t* title, bool folder, std::wstring& out) {
    IFileDialog* dialog = nullptr;
    const HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&dialog));
    if (FAILED(hr) || dialog == nullptr) return false;
    dialog->SetTitle(title);
    DWORD options = 0;
    dialog->GetOptions(&options);
    if (folder) dialog->SetOptions(options | FOS_PICKFOLDERS);
    COMDLG_FILTERSPEC filters[] = {
        {L"可执行文件", L"*.exe"},
        {L"所有文件", L"*.*"},
    };
    if (!folder) dialog->SetFileTypes(2, filters);
    const bool ok = SUCCEEDED(dialog->Show(owner));
    if (ok) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && item != nullptr) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path != nullptr) {
                out = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
    return ok && !out.empty();
}

void StartWorker(int mode) {
    if (g_busy) return;
    g_capture_hotkey = false;
    g_busy = true;
    g_attached = false;
    g_status_is_error = false;
    g_status_is_success = false;
    PostStatus(mode == ID_START ? L"=== 启动并附加 ===" : L"=== 一键注入 ===");
    if (g_hwnd != nullptr) InvalidateRect(g_hwnd, nullptr, FALSE);
    CreateThread(nullptr, 0, Worker, reinterpret_cast<LPVOID>(static_cast<INT_PTR>(mode)),
                 0, nullptr);
}

void SetChoice(LaunchChoice choice) {
    g_config.choice = choice;
    const wchar_t* value = choice == LaunchChoice::Launcher ? L"launcher"
                          : choice == LaunchChoice::Direct ? L"direct" : L"auto";
    WriteIniString(L"LaunchMode", value);
}

void Activate(Hotspot id) {
    if (id == Hotspot::None) return;
    if (!Enabled(id)) return;
    switch (id) {
        case Hotspot::TabLaunch:
            g_mode = Mode::Launch;
            g_capture_hotkey = false;
            break;
        case Hotspot::TabSettings:
            g_mode = Mode::Settings;
            g_capture_hotkey = false;
            break;
        case Hotspot::Minimize:
            ShowWindow(g_hwnd, SW_MINIMIZE);
            return;
        case Hotspot::Close:
            PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
            return;
        case Hotspot::ChoiceAuto:
            SetChoice(LaunchChoice::Auto);
            break;
        case Hotspot::ChoiceLauncher:
            SetChoice(LaunchChoice::Launcher);
            break;
        case Hotspot::ChoiceDirect:
            SetChoice(LaunchChoice::Direct);
            break;
        case Hotspot::BrowseLauncher: {
            std::wstring path;
            if (PickFile(g_hwnd, L"选择官方启动器", false, path)) {
                g_config.launcher = path;
                WriteIniString(L"LauncherPath", path);
                PostStatus(L"启动器路径已更新: " + path);
            }
            break;
        }
        case Hotspot::BrowseGame: {
            std::wstring path;
            if (PickFile(g_hwnd, L"选择游戏目录", true, path)) {
                g_config.game = path;
                WriteIniString(L"GamePath", path);
                PostStatus(L"游戏目录已更新: " + path);
            }
            break;
        }
        case Hotspot::ToggleAuto:
            g_config.auto_detect = !g_config.auto_detect;
            WriteIniBool(L"AutoDetect", g_config.auto_detect);
            break;
        case Hotspot::ToggleOpenUi:
            g_config.open_ui = !g_config.open_ui;
            WriteIniBool(L"OpenPluginUI", g_config.open_ui);
            break;
        case Hotspot::ToggleCloseAfter:
            g_config.close_after = !g_config.close_after;
            WriteIniBool(L"CloseAfterAttach", g_config.close_after);
            break;
        case Hotspot::Refresh:
            RefreshStatus(true);
            PostStatus(g_process.pid == 0 ? L"刷新完成：暂未发现游戏进程。"
                                          : L"刷新完成：发现游戏进程 pid=" +
                                                std::to_wstring(g_process.pid));
            break;
        case Hotspot::Primary:
            StartWorker(ID_START);
            return;
        case Hotspot::Inject:
            StartWorker(ID_INJECT);
            return;
        case Hotspot::WaitMinus:
            g_config.wait_seconds = std::max(5, g_config.wait_seconds - 5);
            WriteIniInt(L"LoadWaitSeconds", g_config.wait_seconds);
            break;
        case Hotspot::WaitPlus:
            g_config.wait_seconds = std::min(180, g_config.wait_seconds + 5);
            WriteIniInt(L"LoadWaitSeconds", g_config.wait_seconds);
            break;
        case Hotspot::PostMinus:
            g_config.post_seconds = std::max(0, g_config.post_seconds - 1);
            WriteIniInt(L"PostInjectSeconds", g_config.post_seconds);
            break;
        case Hotspot::PostPlus:
            g_config.post_seconds = std::min(60, g_config.post_seconds + 1);
            WriteIniInt(L"PostInjectSeconds", g_config.post_seconds);
            break;
        case Hotspot::Hotkey:
            g_capture_hotkey = true;
            PostStatus(L"请按下新的界面热键，按 Esc 取消。");
            break;
        case Hotspot::OpenIni: {
            const std::wstring params = Quote(g_ini_path);
            ShellExecuteW(nullptr, L"open", L"notepad.exe", params.c_str(), nullptr, SW_SHOW);
            PostStatus(L"配置已打开；外部修改请重启启动器后生效。");
            break;
        }
        case Hotspot::Reset:
            g_config.auto_detect = true;
            g_config.open_ui = true;
            g_config.close_after = true;
            g_config.wait_seconds = 30;
            g_config.post_seconds = 8;
            g_config.toggle = 0x2D;
            SetChoice(LaunchChoice::Auto);
            WriteIniBool(L"AutoDetect", true);
            WriteIniBool(L"OpenPluginUI", true);
            WriteIniBool(L"CloseAfterAttach", true);
            WriteIniInt(L"LoadWaitSeconds", 30);
            WriteIniInt(L"PostInjectSeconds", 8);
            WriteIniHex(L"ToggleKey", 0x2D);
            PostStatus(L"已恢复默认设置（路径保留）。");
            break;
        default:
            break;
    }
    if (g_hwnd != nullptr) InvalidateRect(g_hwnd, nullptr, FALSE);
}

void Paint(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    if (hdc == nullptr) return;
    RECT client{};
    GetClientRect(hwnd, &client);
    const int width = client.right;
    const int height = client.bottom;
    if (width <= 0 || height <= 0) {
        EndPaint(hwnd, &ps);
        return;
    }
    ComputeLayout(width, height);

    // Draw into an off-screen bitmap and blit once so timer refreshes and hover
    // changes never flicker.
    HDC mem_dc = CreateCompatibleDC(hdc);
    HBITMAP bitmap = CreateCompatibleBitmap(hdc, width, height);
    if (mem_dc != nullptr && bitmap != nullptr) {
        HGDIOBJ old_bitmap = SelectObject(mem_dc, bitmap);
        {
            Graphics g(mem_dc);
            g.SetSmoothingMode(SmoothingModeHighQuality);
            g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
            DrawBackground(g, width, height);
            DrawTitleBar(g);
            DrawModeBar(g);
            DrawCard(g);
            if (g_mode == Mode::Launch) DrawLaunchMode(g);
            else DrawSettingsMode(g);
        }
        BitBlt(hdc, 0, 0, width, height, mem_dc, 0, 0, SRCCOPY);
        SelectObject(mem_dc, old_bitmap);
    }
    if (bitmap != nullptr) DeleteObject(bitmap);
    if (mem_dc != nullptr) DeleteDC(mem_dc);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_CREATE:
            g_hwnd = hwnd;
            SetTimer(hwnd, IDT_REFRESH, 1000, nullptr);
            RefreshStatus(true);
            Log(L"运行时 DLL: " + g_process.dll +
                (FileExists(g_process.dll) ? L" (已找到)" : L" (未找到)"));
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE: {
            const int width = LOWORD(lparam);
            const int height = HIWORD(lparam);
            ComputeLayout(width, height);
            if (IsZoomed(hwnd)) {
                SetWindowRgn(hwnd, nullptr, TRUE);
            } else {
                HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, 18, 18);
                SetWindowRgn(hwnd, region, TRUE);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* mm = reinterpret_cast<MINMAXINFO*>(lparam);
            mm->ptMinTrackSize.x = 1100;
            mm->ptMinTrackSize.y = 760;
            return 0;
        }
        case WM_TIMER:
            if (wparam == IDT_REFRESH && !g_busy && !g_attached && !g_dragging && !IsIconic(hwnd)) {
                if (RefreshStatus(false)) InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_PAINT:
            Paint(hwnd);
            return 0;
        case WM_APP_AUTO:
            StartWorker(static_cast<int>(wparam));
            return 0;
        case WM_APP_STATUS: {
            auto* text = reinterpret_cast<std::wstring*>(lparam);
            if (text != nullptr) {
                HandleStatus(*text);
                delete text;
            }
            return 0;
        }
        case WM_APP_DONE:
            g_busy = false;
            RefreshStatus(true);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_SETCURSOR:
            if (g_hover != Hotspot::None && LOWORD(lparam) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE: {
            POINT p{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            if (!g_tracking_mouse) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                if (TrackMouseEvent(&tme)) g_tracking_mouse = true;
            }
            const Hotspot hover = HitTest(p);
            if (hover != g_hover) {
                g_hover = hover;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (g_dragging) {
                POINT now{};
                GetCursorPos(&now);
                SetWindowPos(hwnd, nullptr,
                             g_drag_window.x + now.x - g_drag_cursor.x,
                             g_drag_window.y + now.y - g_drag_cursor.y,
                             0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            g_tracking_mouse = false;
            g_hover = Hotspot::None;
            g_pressed = Hotspot::None;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN: {
            POINT p{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            SetCapture(hwnd);
            const Hotspot hit = HitTest(p);
            if (hit != Hotspot::None) {
                g_pressed = hit;
            } else if (p.y < CAPTION_HEIGHT && !IsZoomed(hwnd)) {
                g_dragging = true;
                GetCursorPos(&g_drag_cursor);
                RECT wr{};
                GetWindowRect(hwnd, &wr);
                g_drag_window = {wr.left, wr.top};
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT p{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            const Hotspot hit = HitTest(p);
            if (hit != Hotspot::None && hit == g_pressed) Activate(hit);
            g_pressed = Hotspot::None;
            g_dragging = false;
            ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            POINT p{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            if (p.y < CAPTION_HEIGHT && HitTest(p) == Hotspot::None) {
                ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (g_capture_hotkey) {
                const unsigned int vk = static_cast<unsigned int>(wparam);
                g_capture_hotkey = false;
                if (vk == VK_ESCAPE) {
                    PostStatus(L"已取消热键捕获。");
                } else {
                    g_config.toggle = vk;
                    WriteIniHex(L"ToggleKey", vk);
                    PostStatus(L"界面热键已更新: " + HotkeyName(vk));
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wparam == VK_ESCAPE && g_busy == false) {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, IDT_REFRESH);
            g_hwnd = nullptr;
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    InitPaths();
    ParseCommandLine();
    g_config = LoadConfig();
    Log(L"GUI launcher start (Cabbird-style main page)");

    GdiplusStartupInput gdiplus_input;
    GdiplusStartup(&g_gdiplus_token, &gdiplus_input, nullptr);
    CoInitialize(nullptr);
    g_icon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));

    WNDCLASSW wc{};
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = g_icon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"GameHelperWindow";
    RegisterClassW(&wc);

    const int width = 1266;
    const int height = 846;
    const int x = (GetSystemMetrics(SM_CXSCREEN) - width) / 2;
    const int y = (GetSystemMetrics(SM_CYSCREEN) - height) / 2;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, L"GameHelperWindow",
                                L"GameHelper",
                                WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                x, y, width, height, nullptr, nullptr, hInstance, nullptr);
    if (hwnd == nullptr) {
        CoUninitialize();
        GdiplusShutdown(g_gdiplus_token);
        return 1;
    }
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    if (g_auto_action != 0) {
        // Started by the UAC-elevated relaunch: run the requested action right away.
        PostMessageW(hwnd, WM_APP_AUTO, static_cast<WPARAM>(g_auto_action), 0);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    // Release GDI+ and COM explicitly, then terminate directly: returning from
    // wWinMain crashed during CRT static teardown (ntdll 0xC0000005) on this build.
    GdiplusShutdown(g_gdiplus_token);
    CoUninitialize();
    ExitProcess(static_cast<UINT>(msg.wParam));
}
