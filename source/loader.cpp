// Qt/HDK-independent package entry. All inspection/loading runs outside DllMain.
#include <windows.h>
#include <atomic>
#include <cstring>
#include <string>
#include "hooks/host_runtime.h"

namespace {
using namespace HoudiniChineseEngine;
using HoudiniChineseHost::modulePath;
using HoudiniChineseHost::fileVersion;
HMODULE g_loader = nullptr;
std::atomic<HMODULE> g_engine{nullptr};
SRWLOCK g_statusLock = SRWLOCK_INIT;
LoaderStatus g_status;

void publish(Status status, DWORD error = 0, const Identity *host = nullptr) noexcept {
    AcquireSRWLockExclusive(&g_statusLock);
    g_status.status = status;
    g_status.error = error;
    if (host) g_status.host = *host;
    ReleaseSRWLockExclusive(&g_statusLock);
}

struct Module final {
    HMODULE handle = nullptr;
    ~Module() { if (handle) FreeLibrary(handle); }
};

template <typename Function> Function entry(HMODULE module, const char *name) noexcept {
    const FARPROC address = module ? GetProcAddress(module, name) : nullptr;
    Function result = nullptr;
    static_assert(sizeof(result) == sizeof(address));
    std::memcpy(&result, &address, sizeof(result));
    return result;
}

// Read an embedded resource as data: this cannot execute an engine or load Qt.
bool readIdentity(const std::wstring &path, Identity &identity) {
    Module image;
    image.handle = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!image.handle) return false;
    HRSRC resource = FindResourceW(image.handle, MAKEINTRESOURCEW(kIdentityResource), MAKEINTRESOURCEW(10));
    if (!resource || SizeofResource(image.handle, resource) != sizeof(identity)) return false;
    HGLOBAL loaded = LoadResource(image.handle, resource);
    if (!loaded) return false;
    const void *data = LockResource(loaded);
    if (!data) return false;
    std::memcpy(&identity, data, sizeof(identity));
    return true;
}

HMODULE loadEngine(const std::wstring &path, const Identity &host) {
    // Hold the file without write/delete sharing from validation through load.
    // Updating a running plugin is intentionally a next-process operation.
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        publish(Status::EngineMissing, GetLastError(), &host);
        return nullptr;
    }
    struct CloseFile { HANDLE value; ~CloseFile() { CloseHandle(value); } } held{file};
    Identity engine;
    if (!readIdentity(path, engine) || !matches(engine, host)) {
        publish(Status::IdentityMismatch, ERROR_REVISION_MISMATCH, &host);
        return nullptr;
    }
    // Restrict dependency search to the package, host executable and System32.
    HMODULE loaded = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_APPLICATION_DIR |
        LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!loaded) publish(Status::LoadFailed, GetLastError(), &host);
    return loaded;
}

DWORD runLoader() {
    const std::wstring hostPath = modulePath(nullptr);
    if (!HoudiniChineseHost::isGuiExecutable(hostPath)) {
        publish(Status::UnsupportedHost);
        return 0;
    }
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(g_loader), &pinned)) {
        publish(Status::InternalError, GetLastError());
        return 1;
    }
    Module ut, core;
    unsigned qtMajor = 0;
    for (unsigned attempt = 0; attempt < 300; ++attempt) {
        if (!ut.handle) GetModuleHandleExW(0, L"libUT.dll", &ut.handle);
        if (!core.handle) {
            if (GetModuleHandleExW(0, L"Qt6Core.dll", &core.handle)) qtMajor = 6;
            else if (GetModuleHandleExW(0, L"Qt5Core.dll", &core.handle)) qtMajor = 5;
        }
        if (ut.handle && core.handle) break;
        Sleep(100);
    }
    if (!ut.handle || !core.handle) {
        publish(Status::HostTimeout);
        return 1;
    }
    if (GetModuleHandleW(qtMajor == 6 ? L"Qt5Core.dll" : L"Qt6Core.dll")) {
        publish(Status::MixedQtRuntime);
        return 1;
    }
    const auto getHdk = entry<unsigned (__cdecl *)()>(ut.handle, "?UTgetHDKAPIVersion@@YAIXZ");
    Identity host;
    host.hdk = getHdk ? getHdk() : 0;
    DWORD version[4] = {};
    if (!HoudiniChineseHost::readHoudiniVersion(hostPath, host)) {
        publish(Status::UnsupportedHost, GetLastError());
        return 1;
    }
    if (!fileVersion(modulePath(core.handle), version) || version[0] != qtMajor) {
        publish(Status::MixedQtRuntime);
        return 1;
    }
    host.qtMajor = version[0]; host.qtMinor = version[1]; host.qtPatch = version[2];
    const auto getQt = entry<const char *(__cdecl *)()>(core.handle, "qVersion");
    const std::string expected = std::to_string(host.qtMajor) + "." +
        std::to_string(host.qtMinor) + "." + std::to_string(host.qtPatch);
    if (!getQt || !getQt() || expected != getQt()) {
        publish(Status::MixedQtRuntime, ERROR_REVISION_MISMATCH, &host);
        return 1;
    }
    if (qtMajor != 6) {
        publish(Status::IdentityMismatch, ERROR_REVISION_MISMATCH, &host);
        return 1;
    }
    if (!HoudiniChineseHost::hasConsistentQtComponents(hostPath, host)) {
        publish(Status::MixedQtRuntime, ERROR_REVISION_MISMATCH, &host);
        return 1;
    }
    publish(Status::Starting, 0, &host);
    // Refuse duplicate installations in the same process, including copies of
    // this package under a different directory.
    const std::wstring engineName = fileName(host);
    if (GetModuleHandleW(engineName.c_str())) {
        publish(Status::AlreadyLoaded, ERROR_ALREADY_EXISTS, &host);
        return 1;
    }
    const std::wstring ownPath = modulePath(g_loader);
    const std::wstring selectedPath = enginePath(
        ownPath.substr(0, ownPath.find_last_of(L"\\/")), host);
    HMODULE engine = loadEngine(selectedPath, host);
    if (!engine) return 1;
    const auto start = entry<BOOL (WINAPI *)()>(engine, "HoudiniChineseStartEngine");
    if (!start || !start()) {
        // Never unload a partially initialized engine that may own callbacks.
        publish(Status::StartFailed, ERROR_DLL_INIT_FAILED, &host);
        return 1;
    }
    g_engine.store(engine, std::memory_order_release);
    publish(Status::Loaded, 0, &host);
    return 0;
}

DWORD WINAPI worker(LPVOID) noexcept {
    try { return runLoader(); }
    catch (...) { publish(Status::InternalError); return 1; }
}
} // namespace

extern "C" __declspec(dllexport) BOOL WINAPI
HoudiniChineseGetLoaderStatus(HoudiniChineseEngine::LoaderStatus *output, DWORD size) noexcept {
    if (!output || size != sizeof(*output)) return FALSE;
    AcquireSRWLockShared(&g_statusLock);
    *output = g_status;
    ReleaseSRWLockShared(&g_statusLock);
    return TRUE;
}

extern "C" __declspec(dllexport) void WINAPI
HoudiniChineseEnableHookDiagnostics(BOOL enabled) noexcept {
    const auto function = entry<void (WINAPI *)(BOOL)>(g_engine.load(std::memory_order_acquire),
                                                     "HoudiniChineseEnableHookDiagnostics");
    if (function) function(enabled);
}

extern "C" __declspec(dllexport) BOOL WINAPI
HoudiniChineseRequestHookReport(const wchar_t *path) noexcept {
    const auto function = entry<BOOL (WINAPI *)(const wchar_t *)>(g_engine.load(std::memory_order_acquire),
                                                               "HoudiniChineseRequestHookReport");
    return function ? function(path) : FALSE;
}

extern "C" __declspec(dllexport) BOOL WINAPI
HoudiniChineseNotifyUIReady() noexcept {
    const auto function = entry<BOOL (WINAPI *)()>(g_engine.load(std::memory_order_acquire),
                                                  "HoudiniChineseNotifyUIReady");
    return function ? function() : FALSE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_loader = instance;
        DisableThreadLibraryCalls(instance);
        HANDLE thread = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread); // No waiting under the loader lock.
        else publish(Status::InternalError, GetLastError());
    }
    return TRUE;
}
