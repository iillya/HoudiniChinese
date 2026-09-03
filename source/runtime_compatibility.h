#pragma once

#include <cstdint>

namespace HoudiniChineseCompatibility {

// The display layer is implemented against Qt 6. Houdini 20.5 is the oldest
// release for which SideFX provided a Qt 6 build; Houdini 21 and 22 use Qt 6
// in their main Windows builds. Qt 5 editions intentionally fail closed.
constexpr bool isSupportedRelease(int major, int minor) noexcept {
    return (major == 20 && minor == 5) ||
           (major == 21 && minor == 0) ||
           (major == 22 && minor == 0);
}

constexpr bool isMatchingHdkApi(std::uint32_t compiled,
                                std::uint32_t runtime) noexcept {
    return compiled != 0 && runtime != 0 && compiled == runtime;
}

constexpr bool isQt6Major(int major) noexcept {
    return major == 6;
}

} // namespace HoudiniChineseCompatibility
