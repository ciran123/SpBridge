// SpBridgeLauncher: GUI launcher with start-game and one-click inject flows.
#include <Windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr UINT WM_APP_STATUS = WM_APP + 1;
constexpr UINT WM_APP_DONE = WM_APP + 2;
constexpr int ID_BTN_START = 1001;
constexpr int ID_BTN_INJECT = 1002;
constexpr int ID_BTN_EXIT = 1003;

HWND g_hwnd = nullptr;
HWND g_status = nullptr;
HWND g_start = nullptr;
HWND g_inject = nullptr;
std::wstring g_status_text;
bool g_busy = false;
bool g_no_elevate = false;
bool g_show_error = false;

std::wstring g_ini_path;
std::wstring g_log_path;

struct Config {
    bool auto_detect = true;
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

void InitPaths() {
    g_ini_path = Join(ExeDir(), L"SpBridgeLauncher.ini");
    g_log_path = Join(ExeDir(), L"SpBridgeLauncher.log");
}

void Log(const std::wstring& text) {
    OutputDebugStringW((L"[launcher] " + text + L"\n").c_str());
    FILE* file = nullptr;
    if (_wfopen_s(&file, g_log_path.c_str(), L"a") == 0 && file != nullptr) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char prefix[64]{};
        std::snprintf(prefix, sizeof(prefix), "%02d:%02d:%02d ", st.wHour, st.wMinute,
                      st.wSecond);
        const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
                                          static_cast<int>(text.size()), nullptr, 0,
                                          nullptr, nullptr);
        std::string utf8(static_cast<size_t>(n), '\0');
        if (n > 0) {
            WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                &utf8[0], n, nullptr, nullptr);
        }
        std::fwrite(prefix, 1, std::strlen(prefix), file);
        std::fwrite(utf8.data(), 1, utf8.size(), file);
        std::fwrite("\n", 1, 1, file);
        std::fclose(file);
    }
}

void PostStatus(const std::wstring& text) {
    Log(text);
    if (g_hwnd != nullptr) {
        PostMessageW(g_hwnd, WM_APP_STATUS, 0,
                     reinterpret_cast<LPARAM>(new std::wstring(text)));
    }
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
    wchar_t exe[MAX_PATH]{
    };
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

struct WindowInfo {
    DWORD pid{};
    HWND hwnd{};
};

std::vector<WindowInfo> g_windows;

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
        PostStatus(L"候选: " + proc + L" pid=" + std::to_wstring(win.pid) +
                   L" 分数=" + std::to_wstring(score));
        if (score > best_score) {
            best_score = score;
            best = win.pid;
            name = proc;
        }
    }
    return best;
}

bool FileExists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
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

Config LoadConfig() {
    Config c;
    const std::wstring base = ExeDir();
    c.auto_detect = IniInt(L"AutoDetect", 1) != 0;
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
    if (c.auto_detect && (c.target.empty() || c.target == L"TARGET_PROCESS.exe")) {
        std::wstring name;
        pid = AutoFindProcess(c.keywords, name);
        if (pid != 0) {
            c.target = name;
            PostStatus(L"自动识别进程: " + name + L" pid=" + std::to_wstring(pid));
        } else {
            PostStatus(L"暂未发现游戏窗口，将按进程名等待。");
        }
    }
    if (pid == 0 && !c.target.empty() && c.target != L"TARGET_PROCESS.exe") {
        pid = FindProcess(c.target);
    }
    if (c.dll.empty() || !FileExists(c.dll)) {
        const std::wstring found = AutoFindDll(ExeDir(), c.search_depth);
        if (!found.empty()) {
            c.dll = found;
            PostStatus(L"自动发现运行时: " + found);
        }
    }
}

bool StartProcess(const std::wstring& path, const std::wstring& args) {
    if (path.empty()) return false;
    std::wstring cmd = L"\"" + path + L"\"";
    if (!args.empty()) cmd += L" " + args;
    std::vector<wchar_t> buffer(cmd.begin(), cmd.end());
    buffer.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, buffer.data(), nullptr, nullptr, FALSE,
                                   CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (!ok) return false;
    PostStatus(L"已启动: " + path);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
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

bool InjectAndOpen(DWORD pid, const std::wstring& dll, int wait_seconds,
                   int post_seconds, unsigned int toggle) {
    PostStatus(L"等待游戏加载 " + std::to_wstring(wait_seconds) + L" 秒...");
    std::this_thread::sleep_for(std::chrono::seconds(wait_seconds));
    PostStatus(L"正在注入运行时 DLL...");
    std::wstring detail;
    if (!InjectDll(pid, dll, detail)) {
        PostStatus(L"注入失败: " + detail);
        if (g_show_error) MessageBoxW(nullptr, detail.c_str(), L"SpBridge", MB_ICONERROR);
        return false;
    }
    PostStatus(L"注入成功: " + detail);
    std::this_thread::sleep_for(std::chrono::seconds(post_seconds));
    HWND window = FindGameWindow(pid);
    if (window == nullptr) {
        PostStatus(L"未找到游戏窗口，请在游戏内按 Insert 打开界面。");
        return true;
    }
    SetForegroundWindow(window);
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    SendKey(toggle);
    PostStatus(L"已发送 Insert，插件界面应已打开。");
    return true;
}

DWORD WINAPI Worker(LPVOID param) {
    const int mode = static_cast<int>(reinterpret_cast<INT_PTR>(param));
    if (!EnsureElevated()) {
        PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
        return 0;
    }
    Config c = LoadConfig();
    DWORD pid = 0;
    ResolveTargets(c, pid);

    if (mode == ID_BTN_START) {
        if (pid == 0 && !c.launcher.empty()) {
            StartProcess(c.launcher, c.launcher_args);
            for (int i = 0; i < 60 && pid == 0; ++i) {
                Sleep(1000);
                pid = FindProcess(c.target);
            }
            if (pid != 0 && c.click_x >= 0 && c.click_y >= 0) {
                HWND window = FindGameWindow(pid);
                if (window != nullptr) {
                    SetForegroundWindow(window);
                    ClickClient(window, c.click_x, c.click_y);
                    PostStatus(L"已点击启动器“开始游戏”。");
                }
            }
        }
        if (pid == 0 && !c.game.empty()) {
            StartProcess(c.game, L"");
            for (int i = 0; i < 60 && pid == 0; ++i) {
                Sleep(1000);
                pid = FindProcess(c.target);
            }
        }
        if (pid == 0) {
            PostStatus(L"正在等待目标进程出现...");
            for (int i = 0; i < c.wait_seconds && pid == 0; ++i) {
                Sleep(1000);
                pid = FindProcess(c.target);
            }
        }
    }

    if (pid == 0) {
        PostStatus(L"未找到目标进程，请检查配置或先启动游戏。");
    } else if (c.dll.empty() || !FileExists(c.dll)) {
        PostStatus(L"未找到 Backlane.Core.dll，请检查运行时目录。");
    } else {
        InjectAndOpen(pid, c.dll, c.wait_seconds, c.post_seconds, c.toggle);
    }

    PostMessageW(g_hwnd, WM_APP_DONE, 0, 0);
    return 0;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            g_start = CreateWindowExW(0, L"BUTTON", L"开始游戏",
                                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                      24, 24, 150, 40, hwnd,
                                      reinterpret_cast<HMENU>(ID_BTN_START),
                                      nullptr, nullptr);
            g_inject = CreateWindowExW(0, L"BUTTON", L"一键注入",
                                       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                       190, 24, 150, 40, hwnd,
                                       reinterpret_cast<HMENU>(ID_BTN_INJECT),
                                       nullptr, nullptr);
            CreateWindowExW(0, L"BUTTON", L"退出",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            356, 24, 100, 40, hwnd,
                            reinterpret_cast<HMENU>(ID_BTN_EXIT),
                            nullptr, nullptr);
            g_status = CreateWindowExW(0, L"EDIT", L"",
                                       WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY |
                                       WS_VSCROLL | WS_BORDER,
                                       24, 86, 432, 190, hwnd, nullptr, nullptr, nullptr);
            g_status_text =
                L"准备就绪。\r\n"
                L"点击“开始游戏”启动启动器/游戏并自动注入；\r\n"
                L"或点击“一键注入”附加到已运行的游戏。";
            SetWindowTextW(g_status, g_status_text.c_str());
            return 0;
        }
        case WM_APP_STATUS: {
            auto* text = reinterpret_cast<std::wstring*>(lparam);
            g_status_text += L"\r\n" + *text;
            if (g_status_text.size() > 8000) {
                g_status_text = g_status_text.substr(g_status_text.size() - 8000);
            }
            SetWindowTextW(g_status, g_status_text.c_str());
            SendMessageW(g_status, EM_SETSEL, -1, -1);
            delete text;
            return 0;
        }
        case WM_APP_DONE:
            g_busy = false;
            EnableWindow(g_start, TRUE);
            EnableWindow(g_inject, TRUE);
            return 0;
        case WM_COMMAND:
            if (LOWORD(wparam) == ID_BTN_EXIT) {
                PostQuitMessage(0);
                return 0;
            }
            if (!g_busy && (LOWORD(wparam) == ID_BTN_START || LOWORD(wparam) == ID_BTN_INJECT)) {
                g_busy = true;
                EnableWindow(g_start, FALSE);
                EnableWindow(g_inject, FALSE);
                PostStatus(LOWORD(wparam) == ID_BTN_START ? L"=== 开始游戏 ===" : L"=== 一键注入 ===");
                CreateThread(nullptr, 0, Worker,
                             reinterpret_cast<LPVOID>(static_cast<INT_PTR>(LOWORD(wparam))),
                             0, nullptr);
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    InitPaths();
    ParseCommandLine();
    Log(L"GUI launcher start");

    WNDCLASSW wc{};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"SpBridgeLauncher";
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"SpBridgeLauncher",
                                L"SpBridge Launcher",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                CW_USEDEFAULT, CW_USEDEFAULT, 500, 320,
                                nullptr, nullptr, hInstance, nullptr);
    if (hwnd == nullptr) return 1;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}
