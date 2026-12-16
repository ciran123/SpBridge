// SpBridgeLauncher: Cabbird-style GUI shell with start-game and one-click inject flows.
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
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <cwctype>

namespace {

using namespace Gdiplus;

constexpr UINT WM_APP_STATUS = WM_APP + 1;
constexpr UINT WM_APP_DONE = WM_APP + 2;
constexpr UINT_PTR IDT_REFRESH = 1;
constexpr int ID_START = 1001;
constexpr int ID_INJECT = 1002;
constexpr int TITLE_HEIGHT = 68;

enum class Mode { Launch, Settings };

enum class Hotspot {
    None,
    TabLaunch,
    TabSettings,
    Minimize,
    Maximize,
    Close,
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
    std::wstring target = L"TARGET_PROCESS.exe";
    std::wstring runtime = L".";
    std::wstring dll = L"Backlane.Core.dll";
    std::wstring game;
    std::wstring launcher;
    std::wstring launcher_args;
    int click_x = -1;
    int click_y = -1;
    int search_depth = 2;
    int wait_seconds = 30;
    int post_seconds = 8;
    unsigned int toggle = 0x2D;
    std::vector<std::wstring> keywords;
};

struct Layout {
    RECT tabs[2]{};
    RECT minimize{};
    RECT maximize{};
    RECT close{};
    RECT card{};
    RECT launcherBox{};
    RECT browseLauncher{};
    RECT gameBox{};
    RECT browseGame{};
    RECT toggleAuto{};
    RECT toggleOpenUi{};
    RECT toggleCloseAfter{};
    RECT settingsToggleAuto{};
    RECT settingsToggleOpenUi{};
    RECT settingsToggleCloseAfter{};
    RECT refresh{};
    RECT processPanel{};
    RECT logPanel{};
    RECT primary{};
    RECT inject{};
    RECT waitMinus{};
    RECT waitPlus{};
    RECT postMinus{};
    RECT postPlus{};
    RECT hotkey{};
    RECT openIni{};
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
bool g_dragging = false;
POINT g_drag_cursor{};
POINT g_drag_window{};
std::wstring g_ini_path;
std::wstring g_log_path;
std::wstring g_last_status = L"准备就绪。点击“开始游戏并附加”或“一键注入”。";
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
    g_ini_path = Join(ExeDir(), L"SpBridgeLauncher.ini");
    g_log_path = Join(ExeDir(), L"SpBridgeLauncher.log");
}

void Log(const std::wstring& text) {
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

void HandleStatus(const std::wstring& text) {
    g_last_status = text;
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

bool EnsureElevated() {
    if (g_no_elevate || IsElevated()) return true;
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        PostStatus(L"提权失败，请右键以管理员身份运行。");
        return false;
    }
    PostStatus(L"已请求管理员权限；新窗口启动后可关闭本窗口。");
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

BOOL CALLBACK EnumWindowsForPid(HWND hwnd, LPARAM lparam) {
    auto* search = reinterpret_cast<WindowSearch*>(lparam);
    if (!IsWindowVisible(hwnd)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == search->pid) {
        search->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND FindAnyWindow(DWORD pid) {
    WindowSearch search{pid, nullptr};
    EnumWindows(EnumWindowsForPid, reinterpret_cast<LPARAM>(&search));
    return search.hwnd;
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

std::wstring AutoFindDll(const std::wstring& base, int depth) {
    const std::wstring parent = ParentDir(base);
    const std::vector<std::wstring> roots = {
        base, Join(base, L"Backlane"), Join(base, L"runtime"),
        parent, Join(parent, L"Backlane"), Join(parent, L"runtime")
    };
    for (const auto& root : roots) {
        std::wstring found;
        if (FindFileInTree(root, L"Backlane.Core.dll", depth, found)) return found;
    }
    return L"";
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
    const std::wstring found = AutoFindDll(ExeDir(), c.search_depth);
    if (!found.empty()) c.dll = found;
}

Config LoadConfig() {
    Config c;
    const std::wstring base = ExeDir();
    c.auto_detect = IniInt(L"AutoDetect", 1) != 0;
    c.open_ui = IniInt(L"OpenPluginUI", 1) != 0;
    c.close_after = IniInt(L"CloseAfterAttach", 0) != 0;
    c.target = IniString(L"TargetProcess", L"TARGET_PROCESS.exe");
    c.runtime = ResolvePath(IniString(L"RuntimeRoot", L"."), base);
    c.dll = ResolvePath(IniString(L"RuntimeDll", L"Backlane.Core.dll"), c.runtime);
    c.game = ResolvePath(IniString(L"GamePath", L""), base);
    c.launcher = ResolvePath(IniString(L"LauncherPath", L""), base);
    c.launcher_args = IniString(L"LauncherArgs", L"");
    c.click_x = IniInt(L"LauncherClickX", -1);
    c.click_y = IniInt(L"LauncherClickY", -1);
    c.search_depth = IniInt(L"RuntimeSearchDepth", 2);
    c.wait_seconds = IniInt(L"LoadWaitSeconds", 30);
    c.post_seconds = IniInt(L"PostInjectSeconds", 8);
    c.toggle = IniHex(L"ToggleKey", 0x2D);
    c.keywords = Split(IniString(L"ProcessKeywords", L"Client,Shipping,Win64"), L',');
    return c;
}

void ResolveTargets(Config& c, DWORD& pid) {
    if (pid == 0) {
        std::wstring name;
        pid = FindPidQuiet(c, &name);
        if (pid != 0) {
            if (c.auto_detect && IsPlaceholderTarget(c.target)) c.target = name;
            PostStatus(L"自动识别进程: " + name + L" pid=" + std::to_wstring(pid));
        } else {
            PostStatus(L"暂未发现游戏进程，将按进程名等待。");
        }
    }
    ResolveDllQuiet(c);
    if (FileExists(c.dll)) PostStatus(L"运行时: " + c.dll);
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
    const BOOL ok = CreateProcessW(nullptr, buffer.data(), nullptr, nullptr, FALSE,
                                   0, nullptr, nullptr, &si, &pi);
    if (!ok) return 0;
    PostStatus(L"已启动: " + path);
    CloseHandle(pi.hThread);
    const DWORD pid = pi.dwProcessId;
    CloseHandle(pi.hProcess);
    return pid;
}

void SendKey(unsigned int vk) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = static_cast<WORD>(vk);
    SendInput(1, &input, sizeof(input));
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    input.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &input, sizeof(input));
}

void ClickClient(HWND hwnd, int x, int y) {
    POINT origin{0, 0};
    ClientToScreen(hwnd, &origin);
    SetCursorPos(origin.x + x, origin.y + y);
    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
}

bool InjectDll(DWORD pid, const std::wstring& dll, std::wstring& detail) {
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                              PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                              FALSE, pid);
    if (proc == nullptr) {
        detail = L"OpenProcess failed";
        return false;
    }
    const size_t bytes = (dll.size() + 1) * sizeof(wchar_t);
    LPVOID remote = VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote == nullptr) {
        detail = L"VirtualAllocEx failed";
        CloseHandle(proc);
        return false;
    }
    if (!WriteProcessMemory(proc, remote, dll.c_str(), bytes, nullptr)) {
        detail = L"WriteProcessMemory failed";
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
        detail = L"CreateRemoteThread failed";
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

bool InjectAndOpen(DWORD pid, const Config& c, int settle_seconds) {
    if (settle_seconds > 0) {
        PostStatus(L"等待游戏初始化 " + std::to_wstring(settle_seconds) + L" 秒...");
        std::this_thread::sleep_for(std::chrono::seconds(settle_seconds));
    }
    PostStatus(L"正在注入运行时 DLL...");
    std::wstring detail;
    if (!InjectDll(pid, c.dll, detail)) {
        PostStatus(L"注入失败: " + detail);
        if (g_show_error) MessageBoxW(nullptr, detail.c_str(), L"SpBridge", MB_ICONERROR);
        return false;
    }
    PostStatus(L"注入成功: " + detail);
    std::this_thread::sleep_for(std::chrono::seconds(c.open_ui ? c.post_seconds : 1));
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
    SendKey(c.toggle);
    PostStatus(L"已发送打开界面热键。");
    return true;
}

DWORD WINAPI Worker(LPVOID param) {
    const int mode = static_cast<int>(reinterpret_cast<INT_PTR>(param));
    if (!EnsureElevated()) {
        PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return 0;
    }
    Config c = g_config;
    DWORD pid = 0;
    std::wstring name;
    pid = FindPidQuiet(c, &name);
    if (pid != 0) PostStatus(L"已发现进程: " + name + L" pid=" + std::to_wstring(pid));

    if (mode == ID_START) {
        if (pid == 0 && !c.launcher.empty()) {
            const DWORD launcher_pid = StartProcess(c.launcher, c.launcher_args);
            for (int i = 0; i < 15 && launcher_pid != 0 && i < 15; ++i) {
                Sleep(500);
                if (FindAnyWindow(launcher_pid) != nullptr) break;
            }
            if (launcher_pid != 0 && c.click_x >= 0 && c.click_y >= 0) {
                HWND launcher_window = FindAnyWindow(launcher_pid);
                if (launcher_window != nullptr) {
                    SetForegroundWindow(launcher_window);
                    ClickClient(launcher_window, c.click_x, c.click_y);
                    PostStatus(L"已点击启动器“开始游戏”。");
                }
            }
            for (int i = 0; i < c.wait_seconds && pid == 0; ++i) {
                Sleep(1000);
                pid = FindPidQuiet(c, &name);
            }
        }
        if (pid == 0 && !c.game.empty()) {
            StartProcess(c.game, L"");
            for (int i = 0; i < c.wait_seconds && pid == 0; ++i) {
                Sleep(1000);
                pid = FindPidQuiet(c, &name);
            }
        }
        if (pid == 0) {
            PostStatus(L"正在等待目标进程出现...");
            for (int i = 0; i < c.wait_seconds && pid == 0; ++i) {
                Sleep(1000);
                pid = FindPidQuiet(c, &name);
            }
        }
    }

    ResolveTargets(c, pid);
    if (pid == 0) {
        PostStatus(L"未找到目标进程，请检查配置或先启动游戏。");
    } else if (!FileExists(c.dll)) {
        PostStatus(L"未找到 Backlane.Core.dll，请检查运行时目录。");
    } else {
        g_config.dll = c.dll;
        InjectAndOpen(pid, c, c.post_seconds);
        if (c.close_after) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    }
    PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
    return 0;
}

void RefreshStatus(bool refresh_dll = false) {
    std::wstring name;
    const DWORD pid = FindPidQuiet(g_config, &name);
    g_process.pid = pid;
    g_process.name = name;
    g_process.path.clear();
    if (pid != 0) GetProcessPath(pid, g_process.path);
    if (refresh_dll || g_process.dll.empty()) {
        ResolveDllQuiet(g_config);
        g_process.dll = g_config.dll;
    }
}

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

void DrawLabel(Graphics& g, const std::wstring& text, const RectF& r, REAL size, Color color,
              bool bold = false, StringAlignment halign = StringAlignmentNear,
              StringAlignment valign = StringAlignmentCenter, bool ellipsis = false) {
    FontFamily primary_family(L"Microsoft YaHei UI");
    FontFamily fallback_family(L"Microsoft YaHei");
    FontFamily* family = primary_family.IsAvailable() ? &primary_family : &fallback_family;
    Font font(family, size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    StringFormat sf;
    sf.SetAlignment(halign);
    sf.SetLineAlignment(valign);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    if (ellipsis) sf.SetTrimming(StringTrimmingEllipsisCharacter);
    SolidBrush brush(color);
    g.DrawString(text.c_str(), -1, &font, r, &sf, &brush);
}

bool IsHot(Hotspot id) { return g_hover == id; }
bool IsPressed(Hotspot id) { return g_pressed == id && g_hover == id; }
bool Enabled(Hotspot id) {
    if (!g_busy) return true;
    return id == Hotspot::Close || id == Hotspot::Minimize || id == Hotspot::Maximize;
}

void DrawButton(Graphics& g, Hotspot id, const RECT& rc, const std::wstring& text,
                bool primary = false, bool compact = false) {
    const RectF r = ToRectF(rc);
    const bool enabled = Enabled(id);
    const bool hot = IsHot(id) && enabled;
    const bool down = IsPressed(id) && enabled;
    Color fill = primary ? Color(255, 245, 198, 107) : Color(255, 32, 48, 76);
    Color border = primary ? Color(255, 255, 220, 140) : Color(255, 60, 82, 120);
    if (hot) {
        fill = primary ? Color(255, 255, 215, 130) : Color(255, 44, 64, 100);
        border = Color(255, 126, 169, 226);
    }
    if (down) fill = primary ? Color(255, 224, 174, 82) : Color(255, 26, 40, 66);
    if (!enabled) {
        fill = Color(255, 35, 45, 62);
        border = Color(255, 50, 60, 78);
    }
    LinearGradientBrush brush(r, fill, primary ? Color(255, 226, 163, 72) : fill,
                              LinearGradientModeVertical);
    FillRoundRect(g, r, &brush, border, compact ? 10.0f : 14.0f);
    DrawLabel(g, text, r, compact ? 12.0f : 15.0f,
             enabled ? (primary ? Color(255, 28, 32, 42) : Color(255, 232, 240, 255))
                     : Color(255, 128, 140, 158),
             true, StringAlignmentCenter);
}

void DrawToggle(Graphics& g, const RECT& rc, bool value) {
    const RectF r = ToRectF(rc);
    const Color track = value ? Color(255, 81, 151, 226) : Color(255, 53, 66, 88);
    SolidBrush brush(track);
    FillRoundRect(g, r, &brush, Color(255, 88, 110, 145), r.Height / 2.0f);
    const REAL diameter = r.Height - 6.0f;
    const REAL x = value ? r.GetRight() - diameter - 3.0f : r.X + 3.0f;
    SolidBrush knob(Color(255, 245, 249, 255));
    g.FillEllipse(&knob, x, r.Y + 3.0f, diameter, diameter);
}

void DrawTitleBar(Graphics& g, int width) {
    if (g_icon != nullptr) {
        HDC hdc = g.GetHDC();
        DrawIconEx(hdc, 22, 14, g_icon, 40, 40, 0, nullptr, DI_NORMAL);
        g.ReleaseHDC(hdc);
    }
    DrawLabel(g, L"SpBridge 启动器", RectF(74, 10, 280, 30), 20.0f,
             Color(255, 236, 244, 255), true);
    DrawLabel(g, L"本地辅助 · 危险项目请短时限制性使用", RectF(74, 38, 420, 20), 11.0f,
             Color(255, 154, 172, 199));

    struct TitleButton {
        Hotspot id;
        RECT rc;
        wchar_t glyph;
    };
    const TitleButton buttons[] = {
        {Hotspot::Minimize, g_layout.minimize, L'-'},
        {Hotspot::Maximize, g_layout.maximize, L'□'},
        {Hotspot::Close, g_layout.close, L'×'},
    };
    for (const auto& b : buttons) {
        const RectF r = ToRectF(b.rc);
        Color fill = IsHot(b.id) ? Color(255, 45, 60, 86) : Color(255, 28, 40, 62);
        if (b.id == Hotspot::Close && IsHot(b.id)) fill = Color(255, 184, 70, 70);
        SolidBrush brush(fill);
        FillRoundRect(g, r, &brush, Color(255, 63, 79, 106), 9.0f);
        DrawLabel(g, std::wstring(1, b.glyph), r, 16.0f, Color(255, 222, 232, 246), true,
                 StringAlignmentCenter);
    }
    Pen line(Color(255, 48, 66, 92), 1.0f);
    g.DrawLine(&line, PointF(0, static_cast<REAL>(TITLE_HEIGHT - 1)),
               PointF(static_cast<REAL>(width), static_cast<REAL>(TITLE_HEIGHT - 1)));
    LinearGradientBrush accent(RectF(0, 0, 130, 3), Color(255, 245, 198, 107),
                               Color(0, 245, 198, 107), LinearGradientModeHorizontal);
    g.FillRectangle(&accent, RectF(0, 0, 130, 3));
}

void DrawTabs(Graphics& g) {
    const RectF track(RectF(24, 82, 232, 48));
    SolidBrush track_brush(Color(255, 23, 35, 56));
    FillRoundRect(g, track, &track_brush, Color(255, 45, 62, 88), 14.0f);
    const wchar_t* labels[] = {L"启动", L"设置"};
    const Mode modes[] = {Mode::Launch, Mode::Settings};
    const Hotspot ids[] = {Hotspot::TabLaunch, Hotspot::TabSettings};
    for (int i = 0; i < 2; ++i) {
        const bool selected = g_mode == modes[i];
        Color fill = selected ? Color(255, 245, 198, 107) : Color(0, 0, 0, 0);
        if (!selected && IsHot(ids[i])) fill = Color(255, 42, 58, 84);
        SolidBrush brush(fill);
        if (selected) {
            FillRoundRect(g, ToRectF(g_layout.tabs[i]), &brush,
                          Color(255, 255, 220, 140), 11.0f);
        } else {
            g.FillRectangle(&brush, ToRectF(g_layout.tabs[i]));
        }
        DrawLabel(g, labels[i], ToRectF(g_layout.tabs[i]), 14.0f,
                 selected ? Color(255, 30, 34, 44) : Color(255, 182, 199, 222),
                 true, StringAlignmentCenter);
    }
    const bool running = g_busy;
    const RectF badge(272, 92, 112, 30);
    SolidBrush badge_brush(Color(255, 24, 36, 56));
    FillRoundRect(g, badge, &badge_brush, Color(255, 48, 66, 92), 15.0f);
    SolidBrush dot(Color(255, running ? 245 : 85, running ? 198 : 214, running ? 107 : 160));
    g.FillEllipse(&dot, 286, 102, 10, 10);
    DrawLabel(g, running ? L"执行中" : L"就绪", RectF(302, 93, 76, 28), 12.0f,
             Color(255, 206, 220, 238), false, StringAlignmentCenter);
}

void DrawCard(Graphics& g, int width, int height) {
    const RectF r = ToRectF(g_layout.card);
    LinearGradientBrush brush(r, Color(255, 24, 36, 58), Color(255, 18, 29, 48),
                              LinearGradientModeVertical);
    FillRoundRect(g, r, &brush, Color(255, 46, 64, 92), 18.0f);
}

void DrawPathRow(Graphics& g, const std::wstring& label, const std::wstring& value,
                 const RECT& box, const RECT& browse, Hotspot browse_id,
                 const std::wstring& placeholder) {
    const RectF label_r(box.left, box.top - 24, box.right - box.left, 20);
    DrawLabel(g, label, label_r, 12.0f, Color(255, 166, 186, 214), true);
    SolidBrush box_brush(Color(255, 12, 21, 37));
    FillRoundRect(g, ToRectF(box), &box_brush, Color(255, 43, 61, 87), 11.0f);
    const std::wstring shown = value.empty() ? placeholder : value;
    DrawLabel(g, shown, RectF(box.left + 14, box.top, box.right - box.left - 28, box.bottom - box.top),
             12.0f, value.empty() ? Color(255, 120, 139, 165) : Color(255, 226, 236, 250),
             false, StringAlignmentNear, StringAlignmentCenter, true);
    DrawButton(g, browse_id, browse, L"选择", false, true);
}

void DrawToggleRow(Graphics& g, const std::wstring& label, Hotspot id, bool value, int y,
                   int left, int right) {
    const RectF text_r(static_cast<REAL>(left), static_cast<REAL>(y),
                       static_cast<REAL>(right - left - 90), 34.0f);
    DrawLabel(g, label, text_r, 13.0f, Color(255, 220, 232, 248));
    RECT toggle = Rect(right - 68, y + 4, 56, 26);
    DrawToggle(g, toggle, value);
}

void DrawNumberRow(Graphics& g, const std::wstring& label, int value, const RECT& minus,
                   const RECT& plus, int y, int left, int right, Hotspot minus_id,
                   Hotspot plus_id) {
    DrawLabel(g, label, RectF(left, y, right - left - 210, 34), 13.0f,
             Color(255, 220, 232, 248));
    DrawButton(g, minus_id, minus, L"-", false, true);
    DrawButton(g, plus_id, plus, L"+", false, true);
    DrawLabel(g, std::to_wstring(value),
             RectF(minus.right + 6, y, plus.left - minus.right - 12, 34), 13.0f,
             Color(255, 245, 198, 107), true, StringAlignmentCenter);
}

void DrawLaunchMode(Graphics& g) {
    const int cx = g_layout.card.left + 28;
    const int right = g_layout.card.right - 28;
    int y = g_layout.card.top + 30;
    DrawPathRow(g, L"启动器", g_config.launcher, g_layout.launcherBox, g_layout.browseLauncher,
                Hotspot::BrowseLauncher, L"未选择（可留空，直接启动游戏）");
    y += 84;
    DrawPathRow(g, L"游戏目录", g_config.game, g_layout.gameBox, g_layout.browseGame,
                Hotspot::BrowseGame, L"未选择（使用自动探测）");
    y += 84;
    Pen separator(Color(255, 50, 68, 96), 1.0f);
    g.DrawLine(&separator, PointF(cx, y), PointF(right, y));
    y += 12;
    DrawToggleRow(g, L"自动探测游戏进程", Hotspot::ToggleAuto, g_config.auto_detect, y, cx, right);
    y += 38;
    DrawToggleRow(g, L"注入后自动打开插件界面", Hotspot::ToggleOpenUi, g_config.open_ui, y, cx, right);
    y += 38;
    DrawToggleRow(g, L"完成后关闭启动器", Hotspot::ToggleCloseAfter, g_config.close_after, y, cx, right);
    y += 46;

    const RectF process = ToRectF(g_layout.processPanel);
    SolidBrush panel(Color(255, 13, 22, 39));
    FillRoundRect(g, process, &panel, Color(255, 42, 60, 86), 12.0f);
    DrawLabel(g, L"进程状态", RectF(process.X + 16, process.Y + 10, 90, 20), 12.0f,
             Color(255, 166, 186, 214), true);
    DrawButton(g, Hotspot::Refresh, g_layout.refresh, L"刷新", false, true);
    const bool found = g_process.pid != 0;
    SolidBrush status_dot(found ? Color(255, 85, 214, 160) : Color(255, 245, 198, 107));
    g.FillEllipse(&status_dot, process.X + 16, process.Y + 38, 9.0f, 9.0f);
    std::wstring status;
    if (g_busy) status = g_last_status;
    else if (found) {
        status = L"已发现 " + g_process.name + L" · PID " + std::to_wstring(g_process.pid);
    } else {
        status = L"未发现游戏进程 · 开始游戏或打开游戏后点击一键注入";
    }
    DrawLabel(g, status,
             RectF(process.X + 32, process.Y + 32, process.Width - 140, 22), 12.0f,
             found ? Color(255, 226, 240, 250) : Color(255, 198, 173, 118),
             false, StringAlignmentNear, StringAlignmentCenter, true);
    const std::wstring dll = g_process.dll.empty() ? L"运行时未找到" : L"运行时 " + g_process.dll;
    DrawLabel(g, dll, RectF(process.X + 16, process.Y + 56, process.Width - 110, 18), 11.0f,
             Color(255, 142, 162, 190), false, StringAlignmentNear, StringAlignmentCenter, true);

    const RectF log = ToRectF(g_layout.logPanel);
    SolidBrush log_brush(Color(255, 10, 17, 31));
    FillRoundRect(g, log, &log_brush, Color(255, 36, 52, 76), 10.0f);
    const size_t count = std::min<size_t>(3, g_log_lines.size());
    for (size_t i = 0; i < count; ++i) {
        const auto& line = g_log_lines[g_log_lines.size() - count + i];
        DrawLabel(g, line,
                 RectF(log.X + 12, log.Y + 6 + i * 18, log.Width - 24, 18), 10.5f,
                 i + 1 == count ? Color(255, 196, 214, 238) : Color(255, 108, 129, 157),
                 false, StringAlignmentNear, StringAlignmentCenter, true);
    }

    DrawButton(g, Hotspot::Primary, g_layout.primary, L"开始游戏并附加", true);
    DrawButton(g, Hotspot::Inject, g_layout.inject, L"一键注入", false, true);
}

void DrawSettingsMode(Graphics& g) {
    const int cx = g_layout.card.left + 28;
    const int right = g_layout.card.right - 28;
    const int title_y = g_layout.card.top + 24;
    DrawLabel(g, L"启动设置", RectF(cx, title_y, right - cx, 24), 14.0f,
             Color(255, 245, 198, 107), true);
    const int row1 = title_y + 34;
    const int row2 = row1 + 48;
    const int row3 = row2 + 48;
    const int row4 = row3 + 48;
    const int row5 = row4 + 48;
    const int row6 = row5 + 48;
    const int row7 = row6 + 48;
    DrawToggleRow(g, L"自动探测游戏进程", Hotspot::ToggleAuto, g_config.auto_detect, row1, cx, right);
    DrawToggleRow(g, L"注入后自动打开插件界面", Hotspot::ToggleOpenUi, g_config.open_ui, row2, cx, right);
    DrawToggleRow(g, L"完成后关闭启动器", Hotspot::ToggleCloseAfter, g_config.close_after, row3, cx, right);
    DrawNumberRow(g, L"等待游戏加载（秒）", g_config.wait_seconds, g_layout.waitMinus,
                  g_layout.waitPlus, row4, cx, right, Hotspot::WaitMinus, Hotspot::WaitPlus);
    DrawNumberRow(g, L"注入后等待（秒）", g_config.post_seconds, g_layout.postMinus,
                  g_layout.postPlus, row5, cx, right, Hotspot::PostMinus, Hotspot::PostPlus);
    DrawLabel(g, L"插件界面热键", RectF(cx, row6, right - cx - 200, 34), 13.0f,
             Color(255, 220, 232, 248));
    const std::wstring hotkey = g_capture_hotkey ? L"请按键…" : L"热键 " + HotkeyName(g_config.toggle);
    DrawButton(g, Hotspot::Hotkey, g_layout.hotkey, hotkey, false, true);
    DrawLabel(g, L"启动器路径 / 进程关键词", RectF(cx, row7, right - cx - 200, 34), 13.0f,
             Color(255, 220, 232, 248));
    DrawButton(g, Hotspot::OpenIni, g_layout.openIni, L"编辑配置文件", false, true);
    DrawButton(g, Hotspot::Reset, g_layout.reset, L"恢复默认设置", false, true);

    const RectF notice(static_cast<REAL>(cx), static_cast<REAL>(g_layout.card.bottom - 66),
                       static_cast<REAL>(right - cx), 46.0f);
    SolidBrush notice_brush(Color(255, 52, 30, 36));
    FillRoundRect(g, notice, &notice_brush, Color(255, 128, 70, 70), 10.0f);
    DrawLabel(g, L"危险项目：容易封号；高危功能未完全测试，请短时限制性使用。",
             RectF(notice.X + 14, notice.Y, notice.Width - 28, notice.Height), 11.5f,
             Color(255, 255, 174, 174));
}

void ComputeLayout(int width, int height) {
    g_layout = Layout{};
    g_layout.minimize = Rect(width - 116, 16, 32, 32);
    g_layout.maximize = Rect(width - 78, 16, 32, 32);
    g_layout.close = Rect(width - 40, 16, 32, 32);
    g_layout.tabs[0] = Rect(30, 86, 108, 38);
    g_layout.tabs[1] = Rect(142, 86, 108, 38);
    g_layout.card = Rect(24, 142, width - 48, height - 166);

    const int cx = g_layout.card.left + 28;
    const int right = g_layout.card.right - 28;
    const int cw = right - cx;

    // Launch page: y tracks the label line, while path boxes sit 24px below it.
    int y = g_layout.card.top + 30;
    g_layout.launcherBox = Rect(cx, y + 24, cw, 44);
    g_layout.browseLauncher = Rect(right - 92, y + 28, 84, 36);
    y += 84;
    g_layout.gameBox = Rect(cx, y + 24, cw, 44);
    g_layout.browseGame = Rect(right - 92, y + 28, 84, 36);
    y += 84;
    y += 12;
    g_layout.toggleAuto = Rect(right - 68, y + 4, 56, 26);
    y += 38;
    g_layout.toggleOpenUi = Rect(right - 68, y + 4, 56, 26);
    y += 38;
    g_layout.toggleCloseAfter = Rect(right - 68, y + 4, 56, 26);
    y += 46;
    g_layout.processPanel = Rect(cx, y, cw, 82);
    g_layout.refresh = Rect(right - 92, y + 12, 76, 32);
    const int action_y = g_layout.card.bottom - 74;
    const int log_h = std::max(36, action_y - (y + 94) - 12);
    g_layout.logPanel = Rect(cx, y + 94, cw, log_h);
    g_layout.primary = Rect(right - 260, action_y, 250, 52);
    g_layout.inject = Rect(right - 370, action_y + 6, 100, 40);

    // Settings page rows share the same spacing as DrawSettingsMode.
    const int row1 = g_layout.card.top + 58;
    const int row2 = row1 + 48;
    const int row3 = row2 + 48;
    const int row4 = row3 + 48;
    const int row5 = row4 + 48;
    const int row6 = row5 + 48;
    const int row7 = row6 + 48;
    const int row8 = row7 + 48;
    g_layout.settingsToggleAuto = Rect(right - 68, row1 + 4, 56, 26);
    g_layout.settingsToggleOpenUi = Rect(right - 68, row2 + 4, 56, 26);
    g_layout.settingsToggleCloseAfter = Rect(right - 68, row3 + 4, 56, 26);
    g_layout.waitMinus = Rect(right - 164, row4 + 10, 32, 34);
    g_layout.waitPlus = Rect(right - 44, row4 + 10, 32, 34);
    g_layout.postMinus = Rect(right - 164, row5 + 10, 32, 34);
    g_layout.postPlus = Rect(right - 44, row5 + 10, 32, 34);
    g_layout.hotkey = Rect(right - 180, row6, 168, 34);
    g_layout.openIni = Rect(right - 180, row7, 168, 34);
    g_layout.reset = Rect(cx, row8, 168, 34);

    g_hotspots.clear();
    auto add = [](Hotspot id, const RECT& r) { g_hotspots.emplace_back(id, r); };
    add(Hotspot::TabLaunch, g_layout.tabs[0]);
    add(Hotspot::TabSettings, g_layout.tabs[1]);
    add(Hotspot::Minimize, g_layout.minimize);
    add(Hotspot::Maximize, g_layout.maximize);
    add(Hotspot::Close, g_layout.close);
    if (g_mode == Mode::Launch) {
        add(Hotspot::BrowseLauncher, g_layout.browseLauncher);
        add(Hotspot::BrowseGame, g_layout.browseGame);
        add(Hotspot::ToggleAuto, g_layout.toggleAuto);
        add(Hotspot::ToggleOpenUi, g_layout.toggleOpenUi);
        add(Hotspot::ToggleCloseAfter, g_layout.toggleCloseAfter);
        add(Hotspot::Refresh, g_layout.refresh);
        add(Hotspot::Primary, g_layout.primary);
        add(Hotspot::Inject, g_layout.inject);
    } else {
        add(Hotspot::ToggleAuto, g_layout.settingsToggleAuto);
        add(Hotspot::ToggleOpenUi, g_layout.settingsToggleOpenUi);
        add(Hotspot::ToggleCloseAfter, g_layout.settingsToggleCloseAfter);
        add(Hotspot::WaitMinus, g_layout.waitMinus);
        add(Hotspot::WaitPlus, g_layout.waitPlus);
        add(Hotspot::PostMinus, g_layout.postMinus);
        add(Hotspot::PostPlus, g_layout.postPlus);
        add(Hotspot::Hotkey, g_layout.hotkey);
        add(Hotspot::OpenIni, g_layout.openIni);
        add(Hotspot::Reset, g_layout.reset);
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
    PostStatus(mode == ID_START ? L"=== 开始游戏并附加 ===" : L"=== 一键注入 ===");
    if (g_hwnd != nullptr) InvalidateRect(g_hwnd, nullptr, FALSE);
    CreateThread(nullptr, 0, Worker, reinterpret_cast<LPVOID>(static_cast<INT_PTR>(mode)),
                 0, nullptr);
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
        case Hotspot::Maximize:
            ShowWindow(g_hwnd, IsZoomed(g_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            return;
        case Hotspot::Close:
            PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
            return;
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
            g_config.close_after = false;
            g_config.wait_seconds = 30;
            g_config.post_seconds = 8;
            g_config.toggle = 0x2D;
            WriteIniBool(L"AutoDetect", true);
            WriteIniBool(L"OpenPluginUI", true);
            WriteIniBool(L"CloseAfterAttach", false);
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
    ComputeLayout(width, height);

    Graphics g(hdc);
    g.SetSmoothingMode(SmoothingModeHighQuality);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    LinearGradientBrush background(RectF(0, 0, width, height), Color(255, 10, 17, 30),
                                   Color(255, 16, 26, 44), LinearGradientModeVertical);
    g.FillRectangle(&background, RectF(0, 0, width, height));
    DrawTitleBar(g, width);
    DrawTabs(g);
    DrawCard(g, width, height);
    if (g_mode == Mode::Launch) DrawLaunchMode(g);
    else DrawSettingsMode(g);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_CREATE:
            g_hwnd = hwnd;
            SetTimer(hwnd, IDT_REFRESH, 1000, nullptr);
            RefreshStatus(true);
            HandleStatus(g_last_status);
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
            mm->ptMinTrackSize.x = 880;
            mm->ptMinTrackSize.y = 700;
            return 0;
        }
        case WM_TIMER:
            if (wparam == IDT_REFRESH && !g_busy) {
                RefreshStatus(false);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_PAINT:
            Paint(hwnd);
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
            } else if (p.y < TITLE_HEIGHT && !IsZoomed(hwnd)) {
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
            if (p.y < TITLE_HEIGHT && HitTest(p) == Hotspot::None) {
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
    Log(L"GUI launcher start (Cabbird-style shell)");

    GdiplusStartupInput gdiplus_input;
    GdiplusStartup(&g_gdiplus_token, &gdiplus_input, nullptr);
    CoInitialize(nullptr);

    g_config = LoadConfig();
    g_icon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));

    WNDCLASSW wc{};
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = g_icon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"SpBridgeLauncherShell";
    RegisterClassW(&wc);

    const int width = 920;
    const int height = 720;
    const int x = (GetSystemMetrics(SM_CXSCREEN) - width) / 2;
    const int y = (GetSystemMetrics(SM_CYSCREEN) - height) / 2;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, L"SpBridgeLauncherShell",
                                L"SpBridge Launcher",
                                WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                x, y, width, height, nullptr, nullptr, hInstance, nullptr);
    if (hwnd == nullptr) {
        CoUninitialize();
        GdiplusShutdown(g_gdiplus_token);
        return 1;
    }
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    CoUninitialize();
    GdiplusShutdown(g_gdiplus_token);
    return static_cast<int>(msg.wParam);
}
