// SpBridgeLauncher: silent one-click launcher.
// Self-elevates, discovers the target process and runtime folder, injects the
// runtime DLL with a remote thread, then opens the in-game interface.
#include <Windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace {

std::wstring g_ini_path;
std::wstring g_log_path;
bool g_dry_run = false;
bool g_no_elevate = false;
bool g_show_error = false;
bool g_verbose = false;
bool g_list_processes = false;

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
    const std::wstring dir = ExeDir();
    g_ini_path = Join(dir, L"SpBridgeLauncher.ini");
    g_log_path = Join(dir, L"SpBridgeLauncher.log");
}

void Log(const std::wstring& text, bool verbose = false) {
    if (verbose && !g_verbose) return;
    OutputDebugStringW((L"[launcher] " + text + L"\n").c_str());
    FILE* file = nullptr;
    if (_wfopen_s(&file, g_log_path.c_str(), L"a") == 0 && file != nullptr) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::fwprintf(file, L"%02d:%02d:%02d %s\n", st.wHour, st.wMinute, st.wSecond,
                      text.c_str());
        std::fclose(file);
    }
}

void ShowError(const std::wstring& text) {
    if (g_show_error) {
        MessageBoxW(nullptr, text.c_str(), L"SpBridgeLauncher", MB_ICONERROR | MB_OK);
    }
}

void ParseCommandLine() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) return;
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--dry-run") g_dry_run = true;
        else if (arg == L"--no-elevate") g_no_elevate = true;
        else if (arg == L"--show-error") g_show_error = true;
        else if (arg == L"--verbose") g_verbose = true;
        else if (arg == L"--list-processes") g_list_processes = true;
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

void SelfElevate() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = GetCommandLineW();
    sei.nShow = SW_HIDE;
    if (ShellExecuteExW(&sei)) {
        Log(L"elevated instance started; exiting unelevated process");
        std::exit(0);
    }
    Log(L"WARNING: elevation failed; continuing without admin rights");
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
    const std::wstring a = text + L"|";
    const std::wstring b = needle + L"|";
    std::wstring la, lb;
    for (wchar_t c : a) la += static_cast<wchar_t>(towlower(c));
    for (wchar_t c : b) lb += static_cast<wchar_t>(towlower(c));
    return la.find(lb) != std::wstring::npos;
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

bool GetProcessPath(DWORD pid, std::wstring& path);

void LogAllProcesses() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            std::wstring path;
            GetProcessPath(pe.th32ProcessID, path);
            Log(L"process pid=" + std::to_wstring(pe.th32ProcessID) +
                    L" name=" + pe.szExeFile + L" path=" + path);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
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

struct WindowInfo {
    DWORD pid{};
    HWND hwnd{};
    std::wstring title;
};

std::vector<WindowInfo> g_game_windows;

BOOL CALLBACK EnumGameWindows(HWND hwnd, LPARAM) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    wchar_t cls[128]{};
    GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)));
    if (wcscmp(cls, L"UnrealWindow") != 0) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return TRUE;
    wchar_t title[512]{};
    GetWindowTextW(hwnd, title, static_cast<int>(std::size(title)));
    g_game_windows.push_back({pid, hwnd, title});
    return TRUE;
}

std::wstring ProcessName(DWORD pid) {
    std::wstring path;
    if (!GetProcessPath(pid, path)) return L"";
    const size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

DWORD AutoFindTargetProcess(const std::vector<std::wstring>& keywords,
                            std::wstring& found_name) {
    g_game_windows.clear();
    EnumWindows(EnumGameWindows, 0);
    if (g_game_windows.empty()) return 0;

    DWORD best_pid = 0;
    int best_score = -1;
    for (const auto& win : g_game_windows) {
        std::wstring path;
        GetProcessPath(win.pid, path);
        const std::wstring name = ProcessName(win.pid);
        int score = 0;
        for (const auto& key : keywords) {
            if (ContainsI(name, key) || ContainsI(path, key)) score += 2;
        }
        if (ContainsI(name, L"client") || ContainsI(path, L"shipping")) score += 1;
        Log(L"candidate pid=" + std::to_wstring(win.pid) + L" name=" + name +
                L" title=" + win.title + L" score=" + std::to_wstring(score), true);
        if (score > best_score) {
            best_score = score;
            best_pid = win.pid;
            found_name = name;
        }
    }
    return best_pid;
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
    std::wstring pattern = Join(root, L"*");
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW(pattern.c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return false;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
        const std::wstring sub = Join(root, fd.cFileName);
        if (FindFileInTree(sub, filename, depth - 1, out)) {
            FindClose(find);
            return true;
        }
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return false;
}

std::wstring AutoFindRuntimeDll(const std::wstring& base, int depth) {
    const std::wstring parent = ParentDir(base);
    const std::vector<std::wstring> roots = {
        base,
        Join(base, L"Backlane"),
        Join(base, L"runtime"),
        parent,
        Join(parent, L"Backlane"),
        Join(parent, L"runtime"),
    };
    for (const auto& root : roots) {
        std::wstring found;
        if (FindFileInTree(root, L"Backlane.Core.dll", depth, found)) {
            Log(L"runtime dll discovered: " + found, true);
            return found;
        }
    }
    return L"";
}

bool StartProcess(const std::wstring& path, const std::wstring& args,
                  const std::wstring& cwd, PROCESS_INFORMATION& pi) {
    if (path.empty()) return false;
    std::wstring cmd = L"\"" + path + L"\"";
    if (!args.empty()) cmd += L" " + args;
    std::vector<wchar_t> buffer(cmd.begin(), cmd.end());
    buffer.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    const BOOL ok = CreateProcessW(nullptr, buffer.data(), nullptr, nullptr, FALSE,
                                   CREATE_NO_WINDOW, nullptr,
                                   cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    if (!ok) {
        Log(L"CreateProcessW failed for " + path);
        return false;
    }
    Log(L"started: " + path);
    return true;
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
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        CloseHandle(proc);
        return false;
    }
    if (!WriteProcessMemory(proc, remote, dll.c_str(), bytes, nullptr)) {
        detail = L"WriteProcessMemory failed";
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        CloseHandle(proc);
        return false;
    }
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    FARPROC load_library = GetProcAddress(kernel, "LoadLibraryW");
    if (load_library == nullptr) {
        detail = L"GetProcAddress(LoadLibraryW) failed";
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        CloseHandle(proc);
        return false;
    }
    HANDLE thread = CreateRemoteThread(proc, nullptr, 0,
                                       reinterpret_cast<LPTHREAD_START_ROUTINE>(load_library),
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

HWND FindGameWindow(DWORD pid) {
    g_game_windows.clear();
    EnumWindows(EnumGameWindows, 0);
    for (const auto& win : g_game_windows) {
        if (win.pid == pid) return win.hwnd;
    }
    return nullptr;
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

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    InitPaths();
    ParseCommandLine();
    Log(L"launcher start" +
            std::wstring(g_dry_run ? L" [dry-run]" : L"") +
            std::wstring(g_no_elevate ? L" [no-elevate]" : L""));

    if (g_list_processes) {
        LogAllProcesses();
        return 0;
    }

    if (!g_no_elevate && !IsElevated()) {
        SelfElevate();
        return 0;
    }

    const std::wstring base = ExeDir();
    const bool auto_detect = IniInt(L"AutoDetect", 1) != 0;
    std::wstring target = IniString(L"TargetProcess", L"TARGET_PROCESS.exe");
    std::wstring runtime = ResolvePath(IniString(L"RuntimeRoot", L"."), base);
    std::wstring dll = ResolvePath(IniString(L"RuntimeDll", L"Backlane.Core.dll"), runtime);
    const std::wstring game = ResolvePath(IniString(L"GamePath", L""), base);
    const std::wstring launcher = ResolvePath(IniString(L"LauncherPath", L""), base);
    const std::wstring launcher_args = IniString(L"LauncherArgs", L"");
    const int wait_seconds = IniInt(L"LoadWaitSeconds", 30);
    const int post_seconds = IniInt(L"PostInjectSeconds", 8);
    const unsigned int toggle = IniHex(L"ToggleKey", 0x2D);
    const int click_x = IniInt(L"LauncherClickX", -1);
    const int click_y = IniInt(L"LauncherClickY", -1);
    const int search_depth = IniInt(L"RuntimeSearchDepth", 2);
    const auto keywords = Split(IniString(L"ProcessKeywords", L"Client,Shipping,Win64"), L',');

    DWORD pid = 0;
    std::wstring auto_name;
    if (auto_detect && (target.empty() || target == L"TARGET_PROCESS.exe")) {
        pid = AutoFindTargetProcess(keywords, auto_name);
        if (pid != 0) {
            target = auto_name;
            Log(L"auto-detected process: " + target + L" pid=" + std::to_wstring(pid));
        } else {
            Log(L"auto-detect found no UnrealWindow candidate");
        }
    }

    if (dll.empty() || !FileExists(dll)) {
        const std::wstring discovered = AutoFindRuntimeDll(base, search_depth);
        if (!discovered.empty()) {
            dll = discovered;
            runtime = ParentDir(discovered);
            Log(L"runtime folder resolved: " + runtime);
        }
    }

    Log(L"config: target=" + target + L" dll=" + dll);
    if (g_dry_run) {
        Log(L"dry-run complete; no injection performed");
        return 0;
    }

    if (pid == 0) pid = FindProcess(target);

    if (pid == 0 && !launcher.empty()) {
        PROCESS_INFORMATION pi{};
        if (StartProcess(launcher, launcher_args, base, pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        for (int i = 0; i < 60 && pid == 0; ++i) {
            Sleep(1000);
            pid = FindProcess(target);
        }
        if (pid != 0 && click_x >= 0 && click_y >= 0) {
            HWND window = FindGameWindow(pid);
            if (window != nullptr) {
                SetForegroundWindow(window);
                ClickClient(window, click_x, click_y);
                Log(L"clicked launcher start button");
            }
        }
    }

    if (pid == 0 && !game.empty()) {
        PROCESS_INFORMATION pi{};
        if (StartProcess(game, L"", base, pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        for (int i = 0; i < 60 && pid == 0; ++i) {
            Sleep(1000);
            pid = FindProcess(target);
        }
    }

    if (pid == 0) {
        Log(L"waiting for target process " + target + L"...");
        for (int i = 0; i < wait_seconds && pid == 0; ++i) {
            Sleep(1000);
            pid = FindProcess(target);
        }
    }

    if (pid == 0) {
        const std::wstring msg = L"target process not found";
        Log(L"ERROR: " + msg);
        ShowError(msg);
        return 2;
    }

    Log(L"target pid=" + std::to_wstring(pid));
    std::this_thread::sleep_for(std::chrono::seconds(wait_seconds));

    if (dll.empty() || !FileExists(dll)) {
        const std::wstring msg = L"runtime DLL not found: " + dll;
        Log(L"ERROR: " + msg);
        ShowError(msg);
        return 3;
    }

    std::wstring detail;
    const bool ok = InjectDll(pid, dll, detail);
    Log(ok ? L"inject ok: " + detail : L"inject failed: " + detail);
    if (!ok) {
        ShowError(detail);
        return 4;
    }

    std::this_thread::sleep_for(std::chrono::seconds(post_seconds));
    HWND window = FindGameWindow(pid);
    if (window == nullptr) {
        Log(L"game window not found; press toggle key manually");
        return 0;
    }
    SetForegroundWindow(window);
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    SendKey(toggle);
    Log(L"toggle key sent to open interface");
    return 0;
}
