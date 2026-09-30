#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../source/hooks/engine_compatibility.h"
#include <cstring>
#include <iostream>

// Read the real built engine as resource data only. Use exactly the shared
// path resolver used by the loader; never execute the engine in a fake host.
int wmain(int argc, wchar_t** argv) {
    using namespace HoudiniChineseEngine;
    if (argc != 2) return 1;
    Identity host;
    host.hdk = 22000368;
    host.qtMajor = 6; host.qtMinor = 8; host.qtPatch = 3;
    host.houdiniMajor = 22; host.houdiniBuild = 368;
    const std::wstring path = enginePath(argv[1], host);
    HMODULE module = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!module) { std::wcerr << L"Loader engine path missing: " << path << L'\n'; return 2; }
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(kIdentityResource), MAKEINTRESOURCEW(10));
    Identity actual;
    bool valid = resource && SizeofResource(module, resource) == sizeof(actual);
    if (valid) {
        HGLOBAL loaded = LoadResource(module, resource);
        const void* bytes = loaded ? LockResource(loaded) : nullptr;
        valid = bytes != nullptr;
        if (valid) std::memcpy(&actual, bytes, sizeof(actual));
    }
    FreeLibrary(module);
    if (!valid || !matches(actual, host)) return 3;
    std::wcout << L"PASS: actual loader path and engine ABI resource: " << path << L'\n';
    return 0;
}
