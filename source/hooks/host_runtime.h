#pragma once

// Shared Windows inspection for both package loading and direct engine startup.
// No Qt or HDK code executes while reading the host's immutable file identity.
#include <windows.h>
#include <string>
#include <vector>
#include "engine_compatibility.h"

namespace HoudiniChineseHost {
inline std::wstring modulePath(HMODULE module) {
    std::wstring path(32768, L'\0');
    const DWORD count = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (!count || count >= path.size()) return {};
    path.resize(count);
    return path;
}

inline bool isGuiExecutable(const std::wstring &path) noexcept {
    const auto separator = path.find_last_of(L"\\/");
    const wchar_t *name = path.c_str() + (separator == std::wstring::npos ? 0 : separator + 1);
    return !_wcsicmp(name, L"houdini.exe") || !_wcsicmp(name, L"houdinifx.exe") ||
           !_wcsicmp(name, L"houdinicore.exe");
}

inline bool fileVersion(const std::wstring &path, DWORD (&parts)[4]) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size || size > 1024 * 1024) return false;
    std::vector<BYTE> bytes(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, bytes.data())) return false;
    VS_FIXEDFILEINFO *info = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(bytes.data(), L"\\", reinterpret_cast<void **>(&info), &length) ||
        length < sizeof(*info) || !info || info->dwSignature != 0xfeef04bd) return false;
    parts[0] = HIWORD(info->dwFileVersionMS);
    parts[1] = LOWORD(info->dwFileVersionMS);
    parts[2] = HIWORD(info->dwFileVersionLS);
    parts[3] = LOWORD(info->dwFileVersionLS);
    return true;
}

inline bool readHoudiniVersion(const std::wstring &path,
                               HoudiniChineseEngine::Identity &host) {
    DWORD version[4] = {};
    if (!fileVersion(path, version)) return false;
    host.houdiniMajor = version[0]; host.houdiniMinor = version[1];
    // SideFX Windows FILEVERSION is major, minor, stub, build.
    host.houdiniPatch = version[2]; host.houdiniBuild = version[3];
    return host.houdiniMajor != 0;
}

inline bool hasConsistentQtComponents(const std::wstring &hostPath,
                                      const HoudiniChineseEngine::Identity &host) {
    const auto separator = hostPath.find_last_of(L"\\/");
    if (separator == std::wstring::npos || host.qtMajor != 6 ||
        GetModuleHandleW(L"Qt5Core.dll")) return false;
    const std::wstring hostBin = hostPath.substr(0, separator + 1);
    // Inspect all direct Qt dependencies, even if Qml/Quick are still on disk.
    // Hold loaded images while reading their paths and version resources.
    for (const wchar_t *part : {L"Core", L"Gui", L"Widgets", L"Qml", L"Quick"}) {
        const std::wstring dll = L"Qt6" + std::wstring(part) + L".dll";
        struct Reference final {
            HMODULE handle = nullptr;
            ~Reference() { if (handle) FreeLibrary(handle); }
        } held;
        GetModuleHandleExW(0, dll.c_str(), &held.handle);
        const std::wstring expected = hostBin + dll;
        const std::wstring path = held.handle ? modulePath(held.handle) : expected;
        DWORD version[4] = {};
        if (_wcsicmp(path.c_str(), expected.c_str()) || !fileVersion(path, version) ||
            version[0] != host.qtMajor || version[1] != host.qtMinor || version[2] != host.qtPatch)
            return false;
    }
    return true;
}
} // namespace HoudiniChineseHost
