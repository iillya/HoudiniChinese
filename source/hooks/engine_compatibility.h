#pragma once

// The loader and engine share a plain-data ABI. No Qt/HDK types cross it.
#include <cstdint>
#include <string>
#include <string_view>

namespace HoudiniChineseEngine {
inline constexpr std::uint32_t kMagic = 0x48434331;
inline constexpr std::uint32_t kProtocol = 2;
inline constexpr unsigned kIdentityResource = 101;

struct Identity final {
    std::uint32_t magic = kMagic;
    std::uint32_t protocol = kProtocol;
    std::uint32_t machine = 0x8664; // Windows AMD64
    std::uint32_t hdk = 0;
    std::uint32_t qtMajor = 0;
    std::uint32_t qtMinor = 0;
    std::uint32_t qtPatch = 0;
    std::uint32_t houdiniMajor = 0;
    std::uint32_t houdiniMinor = 0;
    std::uint32_t houdiniBuild = 0; // Informational; not the HDK API identity.
    std::uint32_t houdiniPatch = 0; // HDK API identity excludes stub versions.
};
static_assert(sizeof(Identity) == 44);

struct QtVersion final {
    unsigned major = 0, minor = 0, patch = 0;
    bool valid = false;
};

inline QtVersion parseQtVersion(std::string_view text) noexcept {
    QtVersion result;
    unsigned *parts[] = {&result.major, &result.minor, &result.patch};
    std::size_t position = 0;
    for (unsigned part = 0; part < 3; ++part) {
        const std::size_t first = position;
        while (position < text.size() && text[position] >= '0' && text[position] <= '9') {
            const unsigned digit = static_cast<unsigned>(text[position++] - '0');
            if (*parts[part] > (65535u - digit) / 10u) return {};
            *parts[part] = *parts[part] * 10u + digit;
        }
        if (position == first) return {};
        if (part != 2 && (position >= text.size() || text[position++] != '.')) return {};
    }
    result.valid = position == text.size() && result.major != 0;
    return result;
}

inline bool supportsQt(const QtVersion &compiled, const QtVersion &runtime) noexcept {
    // Qt public ABI is backwards compatible within a major release. A binary
    // built with a newer SDK is not assumed to work with an older runtime.
    return compiled.valid && runtime.valid && compiled.major == 6 && runtime.major == 6 &&
        compiled.minor <= 65535 && compiled.patch <= 65535 &&
        runtime.minor <= 65535 && runtime.patch <= 65535 &&
        (runtime.minor > compiled.minor ||
         (runtime.minor == compiled.minor && runtime.patch >= compiled.patch));
}

inline bool hasMatchingHdkObjects(const Identity &engine, const Identity &host) noexcept {
    // Only adapters which construct/read UT_StringHolder or UT_StringRef need
    // the compile-time HDK layout. Opaque-pointer draw adapters resolve their
    // full decorated signatures independently instead of inheriting this gate.
    return engine.hdk != 0 && engine.hdk == host.hdk &&
        engine.houdiniMajor == host.houdiniMajor && engine.houdiniMinor == host.houdiniMinor &&
        engine.houdiniPatch == host.houdiniPatch &&
        (!engine.houdiniPatch || engine.houdiniBuild == host.houdiniBuild);
}

inline bool matches(const Identity &engine, const Identity &host) noexcept {
    const bool identityValid = engine.magic == kMagic && engine.protocol == kProtocol &&
        host.magic == kMagic && host.protocol == kProtocol &&
        engine.machine == 0x8664 && host.machine == 0x8664 &&
        engine.houdiniMajor != 0 && host.houdiniMajor != 0;
    if (!identityValid || !supportsQt({engine.qtMajor, engine.qtMinor, engine.qtPatch, true},
                                     {host.qtMajor, host.qtMinor, host.qtPatch, true})) return false;
    // Stub builds are outside the normal ABI promise; retain the exact guard.
    if (engine.houdiniPatch || host.houdiniPatch) {
        return hasMatchingHdkObjects(engine, host) && engine.qtMinor == host.qtMinor &&
            engine.qtPatch == host.qtPatch;
    }
    return true;
}

inline std::wstring fileName(const Identity &) {
    // Each release package owns one engine; validate its embedded ABI resource.
    return L"HoudiniChineseEngine.dll";
}

inline std::wstring enginePath(const std::wstring &pluginDirectory, const Identity &identity) {
    return pluginDirectory + L"\\bin\\" + fileName(identity);
}

enum class Status : std::uint32_t {
    // MissingHdkApi is retained as a reserved protocol value; an absent HDK
    // accessor now disables object adapters rather than rejecting the package.
    Waiting, Starting, Loaded, UnsupportedHost, HostTimeout,
    MixedQtRuntime, MissingHdkApi, EngineMissing, IdentityMismatch,
    LoadFailed, StartFailed, InternalError, AlreadyLoaded
};

struct LoaderStatus final {
    std::uint32_t size = sizeof(LoaderStatus);
    std::uint32_t protocol = kProtocol;
    Status status = Status::Waiting;
    std::uint32_t error = 0;
    Identity host;
};
static_assert(sizeof(LoaderStatus) == 60);
} // namespace HoudiniChineseEngine
