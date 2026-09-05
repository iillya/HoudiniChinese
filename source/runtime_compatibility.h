#pragma once

#include <cstdint>
#include <string_view>

namespace HoudiniChineseCompatibility {

constexpr bool isMatchingHdkApi(std::uint32_t compiled,
                                std::uint32_t runtime) noexcept {
    return compiled != 0 && runtime != 0 && compiled == runtime;
}

constexpr bool isQt6Major(int major) noexcept { return major == 6; }

constexpr bool isMatchingQtRuntime(std::string_view compiled,
                                   std::string_view runtime) noexcept {
    return !compiled.empty() && compiled == runtime;
}

constexpr bool hasCoreQtCapabilities(bool core, bool gui,
                                     bool widgets) noexcept {
    return core && gui && widgets;
}

constexpr bool isCompatibleRuntime(std::uint32_t compiledHdk,
                                   std::uint32_t runtimeHdk, int qtMajor,
                                   std::string_view compiledQt,
                                   std::string_view runtimeQt, bool core,
                                   bool gui, bool widgets) noexcept {
    return isMatchingHdkApi(compiledHdk, runtimeHdk) && isQt6Major(qtMajor) &&
           isMatchingQtRuntime(compiledQt, runtimeQt) &&
           hasCoreQtCapabilities(core, gui, widgets);
}

} // namespace HoudiniChineseCompatibility
