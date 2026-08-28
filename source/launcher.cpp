// ============================================================================
//  Houdini 中文汉化 - 启动器
// ============================================================================
//  Houdini 没有简单插件入口做纯显示层汉化，所以启动器（与 SpeedTree 一致）
//  采用「挂起启动 + 注入 + 恢复」：用 CREATE_SUSPENDED 启动 houdini.exe，在主
//  线程真正运行前把 HoudiniChineseHook.dll 经远端 LoadLibraryW 线程注入，
//  再 ResumeThread。这样 Hook DLL 从一开始就挂在进程里，Qt 初始化、界面创建
//  时汉化早已就位，避免「注入太晚、界面先以英文渲出、再靠强制重绘补救」的
//  问题（注入时机与 SpeedTree / Toolbag 对齐）。原程序文件从不修改；命令行
//  参数（例如 .hip 工程路径）原样透传给 Houdini。
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <cwchar>
#include <string>
#include <vector>

namespace {

std::wstring ParentDir(const std::wstring &path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"" : path.substr(0, slash);
}

bool IsFile(const std::wstring &path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring ExePath() {
    std::vector<wchar_t> buf(1024);
    while (buf.size() <= 32768) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), (DWORD)buf.size());
        if (!n) return L"";
        if (n < buf.size() - 1) return std::wstring(buf.data(), n);
        buf.resize(buf.size() * 2);
    }
    return L"";
}

// Walk up from the launcher's own directory until houdini.exe is found.
std::wstring FindHoudiniExe(const std::wstring &start) {
    std::wstring dir = start;
    for (int depth = 0; depth < 12; ++depth) {
        const std::wstring found = dir + L"\\houdini.exe";
        if (IsFile(found)) return found;
        std::wstring parent = ParentDir(dir);
        if (parent.empty() || parent == dir) break;
        dir = parent;
    }
    return L"";
}

// Fallback: scan Program Files\Side Effects Software for any installed Houdini
// version, so the launcher is not tied to one hard-coded release.
std::wstring FindHoudiniExeFallback() {
    wchar_t pf[MAX_PATH] = {};
    DWORD pfLen = GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH);
    if (pfLen == 0 || pfLen >= MAX_PATH)
        pfLen = GetEnvironmentVariableW(L"ProgramW6432", pf, MAX_PATH);
    if (!pfLen || pfLen >= MAX_PATH)
        return L"";
    const std::wstring root = std::wstring(pf) + L"\\Side Effects Software\\Houdini *";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(root.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return L"";
    std::wstring best;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        const std::wstring cand = std::wstring(pf) +
            L"\\Side Effects Software\\" + fd.cFileName + L"\\bin\\houdini.exe";
        if (IsFile(cand)) {
            if (best.empty()) best = cand;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}

std::wstring FindHoudiniRoot(const std::wstring &start) {
    std::wstring exe = FindHoudiniExe(start);
    if (exe.empty())
        exe = FindHoudiniExeFallback();
    return exe;
}

bool SameArchitecture(HANDLE targetProcess) {
    using IsWow64Process2Fn = BOOL (WINAPI *)(HANDLE, USHORT *, USHORT *);
    const auto isWow64Process2 = reinterpret_cast<IsWow64Process2Fn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2"));
    if (isWow64Process2) {
        USHORT localProcess = 0, localNative = 0;
        USHORT remoteProcess = 0, remoteNative = 0;
        if (!isWow64Process2(GetCurrentProcess(), &localProcess, &localNative) ||
            !isWow64Process2(targetProcess, &remoteProcess, &remoteNative))
            return false;
        const USHORT localMachine = localProcess ? localProcess : localNative;
        const USHORT remoteMachine = remoteProcess ? remoteProcess : remoteNative;
        return localMachine == remoteMachine;
    }
    BOOL localWow64 = FALSE, remoteWow64 = FALSE;
    return IsWow64Process(GetCurrentProcess(), &localWow64) &&
           IsWow64Process(targetProcess, &remoteWow64) &&
           localWow64 == remoteWow64;
}

// Resolve LoadLibraryW in the TARGET process via the RVA in its own kernel32,
// which is safe even in a freshly-created suspended process where the module
// snapshot may be transiently rejected (a compatibility fallback is kept).
LPTHREAD_START_ROUTINE ResolveLoadLibrary(HANDLE targetProcess, DWORD pid) {
    HMODULE local = GetModuleHandleW(L"kernel32.dll");
    if (!local) return nullptr;
    FARPROC fn = GetProcAddress(local, "LoadLibraryW");
    if (!fn || !SameArchitecture(targetProcess)) return nullptr;
    uintptr_t rva = (uintptr_t)fn - (uintptr_t)local;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W mod{}; mod.dwSize = sizeof(mod);
        if (Module32FirstW(snap, &mod)) {
            do {
                if (_wcsicmp(mod.szModule, L"kernel32.dll") == 0) {
                    CloseHandle(snap);
                    return (LPTHREAD_START_ROUTINE)((uintptr_t)mod.modBaseAddr + rva);
                }
            } while (Module32NextW(snap, &mod));
        }
        CloseHandle(snap);
    }
    return reinterpret_cast<LPTHREAD_START_ROUTINE>(fn);
}

} // namespace

int APIENTRY wWinMain(HINSTANCE, HINSTANCE, PWSTR cmdLine, int) {
    const std::wstring own = ExePath();
    const std::wstring dir = ParentDir(own);
    const std::wstring exePath = FindHoudiniRoot(dir);
    const std::wstring dllPath = dir + L"\\HoudiniChineseHook.dll";

    if (exePath.empty() || !IsFile(dllPath)) {
        MessageBoxW(nullptr,
                    L"找不到 Houdini 的可执行文件或汉化 DLL。\n"
                    L"请重新运行安装程序，修复 HoudiniChineseLauncher 目录。",
                    L"Houdini 中文补丁", MB_OK | MB_ICONERROR);
        return 1;
    }

    STARTUPINFOW si{}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cl = L"\"" + exePath + L"\"";
    if (cmdLine && *cmdLine) { cl += L" "; cl += cmdLine; }
    std::vector<wchar_t> clBuf(cl.begin(), cl.end()); clBuf.push_back(L'\0');

    const std::wstring workDir = ParentDir(exePath);
    if (!CreateProcessW(exePath.c_str(), clBuf.data(), nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED, nullptr, workDir.c_str(), &si, &pi)) {
        MessageBoxW(nullptr, L"无法启动 Houdini。",
                    L"Houdini 中文补丁", MB_OK | MB_ICONERROR);
        return 2;
    }

    size_t bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    void *remote = VirtualAllocEx(pi.hProcess, nullptr, bytes,
                                  MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    SIZE_T written = 0;
    bool pathOk = remote && WriteProcessMemory(pi.hProcess, remote, dllPath.c_str(),
                                               bytes, &written) && written == bytes;

    auto loadLib = pathOk ? ResolveLoadLibrary(pi.hProcess, pi.dwProcessId) : nullptr;
    HANDLE thread = nullptr;
    if (loadLib)
        thread = CreateRemoteThread(pi.hProcess, nullptr, 0, loadLib, remote, 0, nullptr);

    bool ok = false;
    bool threadFinished = false;
    if (thread) {
        DWORD wait = WaitForSingleObject(thread, 30000);
        threadFinished = wait == WAIT_OBJECT_0;
        DWORD result = 0;
        ok = threadFinished && GetExitCodeThread(thread, &result) && result != 0;
        CloseHandle(thread);
    }

    if (ok && ResumeThread(pi.hThread) != (DWORD)-1) {
        ok = true;
    } else {
        ok = false;
        TerminateProcess(pi.hProcess, 3);
        WaitForSingleObject(pi.hProcess, 5000);
        MessageBoxW(nullptr, L"汉化注入失败，已终止 Houdini（原文件未受影响）。",
                    L"Houdini 中文补丁", MB_OK | MB_ICONERROR);
    }

    if (remote && threadFinished)
        VirtualFreeEx(pi.hProcess, remote, 0, MEM_RELEASE);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return ok ? 0 : 3;
}
