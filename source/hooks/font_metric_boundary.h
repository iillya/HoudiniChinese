#pragma once

#include <windows.h>

namespace HoudiniChineseHooks {

// Houdini's UI_QtPlutoStyle measures native menus through libUI's own Qt
// imports, outside QtWidgets. Numeric UI dimensions are allowed in both;
// general host/plug-in metrics can describe asset geometry and stay original.
inline bool mayPatchUiMetrics(HMODULE importer, HMODULE qtWidgets,
                              HMODULE nativeUi = nullptr) noexcept {
    return importer && ((qtWidgets && importer == qtWidgets) ||
                        (nativeUi && importer == nativeUi));
}

// Elision returns a STRING, so its result has a stricter boundary than width.
// This gate authorizes only QtWidgets' internal temporary control labels.
// Native UI imports require a separate adapter that verifies the direct caller
// against resolved display-label function ranges and rejects input ownership.
inline bool mayPatchUiElision(HMODULE importer, HMODULE qtWidgets) noexcept {
    return importer && qtWidgets && importer == qtWidgets;
}

} // namespace HoudiniChineseHooks
