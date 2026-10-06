#pragma once
#include "hook_registry.h"

namespace HoudiniChineseHooks {

// Verified against the Qt 6.5.3 private declaration and exported signatures.
// This ABI has reference position/color arguments; it must never be cast to
// the Qt 6.8 QSGInternalTextNode adapter with its by-value position argument.
inline constexpr char kLegacyQuickLayout[] =
    "?addTextLayout@QQuickTextNode@@QEAAXAEBVQPointF@@PEAVQTextLayout@@"
    "AEBVQColor@@W4TextStyle@QQuickText@@2222HHHH@Z";
inline constexpr char kLegacyQuickDocument[] =
    "?addTextDocument@QQuickTextNode@@QEAAXAEBVQPointF@@PEAVQTextDocument@@"
    "AEBVQColor@@W4TextStyle@QQuickText@@2222HH@Z";

inline const char *fallbackSymbol(HookId id) noexcept {
    if (id == HookId::hookedQSGInlineAddTextLayout) return kLegacyQuickLayout;
    if (id == HookId::hookedQSGInlineAddTextDocument) return kLegacyQuickDocument;
    return nullptr;
}

} // namespace HoudiniChineseHooks
