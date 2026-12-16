// SpBridgeLauncher: self-elevating one-click launcher.
// Starts or waits for the target process, injects the runtime DLL with a remote
// thread, then sends a toggle key to open the in-game interface.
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

void Log(const std::wstring& text) {
    wprintf(L"[launcher] %s\n", text.c_str());
    FILE* file = nullptr;
    if (_wfopen_s(&file, g_log_path.c_str(), L"a") == 0 && file != nullptr) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::fwprintf(file, L"%02d:%02d:%02d %s\n", st.wHour, st.wMinute, st.wSecond,
                      text.c_str());
        std::fclose(file);
    }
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
    const wchar_t* args = ::GetCommandLineW();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = args;
    sei.nShow = SW_SHOWNORMAL;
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
                                   CREATE_NEW_CONSOLE, nullptr,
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

struct WindowSearch {
    DWORD pid{};
    HWND found{};
};

BOOL CALLBACK EnumWindowsForPid(HWND hwnd, LPARAM lparam) {
    auto* search = reinterpret_cast<WindowSearch*>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid || !IsWindowVisible(hwnd)) return TRUE;
    wchar_t cls[128]{};
    GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)));
    if (wcscmp(cls, L"UnrealWindow") == 0) {
        search->found = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND FindGameWindow(DWORD pid) {
    WindowSearch search{pid, nullptr};
    EnumWindows(EnumWindowsForPid, reinterpret_cast<LPARAM>(&search));
    return search.found;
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

int wmain() {
    InitPaths();
    if (!IsElevated()) {
        SelfElevate();
        return 0;
    }

    const std::wstring base = ExeDir();
    const std::wstring runtime = ResolvePath(IniString(L"RuntimeRoot", L"."), base);
    const std::wstring target = IniString(L"TargetProcess", L"TARGET_PROCESS.exe");
    const std::wstring game = ResolvePath(IniString(L"GamePath", L""), base);
    const std::wstring launcher = ResolvePath(IniString(L"LauncherPath", L""), base);
    const std::wstring launcher_args = IniString(L"LauncherArgs", L"");
    const std::wstring dll = ResolvePath(IniString(L"RuntimeDll", L"Backlane.Core.dll"), runtime);
    const int wait_seconds = IniInt(L"LoadWaitSeconds", 30);
    const int post_seconds = IniInt(L"PostInjectSeconds", 8);
    const unsigned int toggle = IniHex(L"ToggleKey", 0x2D);
    const int click_x = IniInt(L"LauncherClickX", -1);
    const int click_y = IniInt(L"LauncherClickY", -1);

    Log(L"config loaded: target=" + target + L" runtime=" + runtime);
    DWORD pid = FindProcess(target);

    if (pid == 0 && !launcher.empty()) {
        PROCESS_INFORMATION pi{};
        if (StartProcess(launcher, launcher_args, base, pi)) {
            WaitForSingleObject(pi.hProcess, 0);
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
        Log(L"ERROR: target process not found");
        return 2;
    }

    Log(L"target pid=" + std::to_wstring(pid));
    std::this_thread::sleep_for(std::chrono::seconds(wait_seconds));

    std::wstring detail;
    const bool ok = InjectDll(pid, dll, detail);
    Log(ok ? L"inject ok: " + detail : L"inject failed: " + detail);
    if (!ok) return 3;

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
