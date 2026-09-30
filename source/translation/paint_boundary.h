#pragma once

#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtWidgets/QWidget>

namespace HoudiniChinesePaintBoundary {

// A QImage/QPixmap may be a control cache or an exported asset. Only a
// proven UI paint entry may authorize nested offscreen drawing on this thread.
inline thread_local unsigned uiPaintDepth = 0;

class UiPaintScope final {
public:
    explicit UiPaintScope(bool active) : active_(active) {
        if (active_) ++uiPaintDepth;
    }
    ~UiPaintScope() {
        if (active_) --uiPaintDepth;
    }
    UiPaintScope(const UiPaintScope &) = delete;
    UiPaintScope &operator=(const UiPaintScope &) = delete;

private:
    bool active_ = false;
};

inline bool hasWidgetTarget(const QPainter *painter) {
    return painter && painter->isActive() &&
           dynamic_cast<QWidget *>(painter->device()) != nullptr;
}

inline bool allowsTranslation(const QPainter *painter, bool provenUi = false) {
    if (!painter || !painter->isActive()) return false;
    QPaintDevice *device = painter->device();
    if (hasWidgetTarget(painter)) return true;
    if (!provenUi && uiPaintDepth == 0) return false;
    return dynamic_cast<QImage *>(device) || dynamic_cast<QPixmap *>(device);
}

} // namespace HoudiniChinesePaintBoundary
