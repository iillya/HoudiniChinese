#include "../source/translation/paint_boundary.h"
#include "../source/hooks/font_metric_boundary.h"
#include "../source/hooks/import_hook.h"

#include <QtGui/QPicture>
#include <QtWidgets/QApplication>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QGraphicsSimpleTextItem>
#include <QtWidgets/QTabBar>

#include <iostream>

using WidgetElide = void *(__cdecl *)(const QFontMetrics *, QString *,
                                      const QString &, Qt::TextElideMode,
                                      int, int);
WidgetElide originalWidgetElide = nullptr;
int widgetElideCalls = 0;

void *probeWidgetElide(const QFontMetrics *metrics, QString *result,
                       const QString &source, Qt::TextElideMode mode,
                       int width, int flags) {
    ++widgetElideCalls;
    const QString display = source.startsWith(QStringLiteral("File"))
        ? QStringLiteral("文件 文件 文件 文件") : source;
    return originalWidgetElide(metrics, result, display, mode, width, flags);
}

class WidgetPaintProbe : public QWidget {
public:
    bool translated = false;
    bool widgetTarget = false;

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        widgetTarget = HoudiniChinesePaintBoundary::hasWidgetTarget(&painter);
        translated = HoudiniChinesePaintBoundary::allowsTranslation(&painter);
    }
};

class ScenePaintProbe : public QGraphicsSimpleTextItem {
public:
    bool exported = false;
    bool exportWouldTranslate = false;

    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
               QWidget *widget) override {
        if (dynamic_cast<QImage *>(painter->device())) {
            exported = true;
            exportWouldTranslate =
                HoudiniChinesePaintBoundary::allowsTranslation(painter,
                                                               widget != nullptr);
        }
        QGraphicsSimpleTextItem::paint(painter, option, widget);
    }
};

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    using namespace HoudiniChinesePaintBoundary;

    QImage image(64, 32, QImage::Format_ARGB32_Premultiplied);
    QPainter imagePainter(&image);
    if (hasWidgetTarget(&imagePainter)) return 13;
    if (allowsTranslation(&imagePainter)) return 1; // possible export
    {
        UiPaintScope uiCache(true);
        if (!allowsTranslation(&imagePainter)) return 2;
    }
    if (allowsTranslation(&imagePainter)) return 3;
    imagePainter.end();

    QPixmap pixmap(64, 32);
    QPainter pixmapPainter(&pixmap);
    if (allowsTranslation(&pixmapPainter)) return 4;
    if (!allowsTranslation(&pixmapPainter, true)) return 5;
    pixmapPainter.end();

    QPicture picture;
    QPainter picturePainter(&picture);
    {
        UiPaintScope uiCache(true);
        if (allowsTranslation(&picturePainter)) return 6; // recorded/exportable
    }
    picturePainter.end();

    WidgetPaintProbe widget;
    widget.setAttribute(Qt::WA_DontShowOnScreen);
    widget.show();
    widget.repaint();
    if (!widget.translated || !widget.widgetTarget) return 7;

    QGraphicsScene scene;
    auto *item = new ScenePaintProbe;
    item->setText(QStringLiteral("Exported label"));
    scene.addItem(item);
    QImage sceneImage(128, 64, QImage::Format_ARGB32_Premultiplied);
    sceneImage.fill(Qt::transparent);
    QPainter scenePainter(&sceneImage);
    scene.render(&scenePainter);
    scenePainter.end();
    if (!item->exported || item->exportWouldTranslate ||
        item->text() != QStringLiteral("Exported label")) return 14;

    const HMODULE widgets = GetModuleHandleW(L"Qt6Widgets.dll");
    const HMODULE host = GetModuleHandleW(nullptr);
    const HMODULE gui = GetModuleHandleW(L"Qt6Gui.dll");
    if (!widgets || !host || !gui) return 8;
    if (!HoudiniChineseHooks::mayPatchUiMetrics(widgets, widgets)) return 9;
    if (HoudiniChineseHooks::mayPatchUiMetrics(host, widgets)) return 10;
    if (HoudiniChineseHooks::mayPatchUiMetrics(gui, widgets)) return 11;
    if (HoudiniChineseHooks::mayPatchUiMetrics(widgets, nullptr)) return 12;
    // Model native UI independently of QtWidgets: numeric measurements are
    // allowed, but an elided string must never flow back into a host model.
    if (!HoudiniChineseHooks::mayPatchUiMetrics(host, widgets, host)) return 20;
    if (HoudiniChineseHooks::mayPatchUiMetrics(gui, widgets, host)) return 21;
    if (!HoudiniChineseHooks::mayPatchUiElision(widgets, widgets)) return 22;
    if (HoudiniChineseHooks::mayPatchUiElision(host, widgets)) return 23;

    // Exercise the same Qt6Widgets IAT boundary used by the engine. A tab's
    // temporary elided label may change, while its source text and a caller
    // outside Qt6Widgets retain the original string and import pointer.
    originalWidgetElide = reinterpret_cast<WidgetElide>(GetProcAddress(
        gui, "?elidedText@QFontMetrics@@QEBA?AVQString@@AEBV2@"
             "W4TextElideMode@Qt@@HH@Z"));
    if (!originalWidgetElide) return 15;
    const auto patch = HoudiniChineseImports::patchModule(
        widgets, reinterpret_cast<void *>(originalWidgetElide),
        reinterpret_cast<void *>(&probeWidgetElide));
    if (!patch.complete() || patch.patched == 0) return 16;
    QTabBar tabs;
    tabs.setUsesScrollButtons(false);
    tabs.setFixedWidth(80);
    const QString tabSource = QStringLiteral("File File File File");
    tabs.addTab(tabSource);
    tabs.setAttribute(Qt::WA_DontShowOnScreen);
    tabs.show();
    tabs.repaint();
    if (widgetElideCalls == 0 || tabs.tabText(0) != tabSource) return 17;
    const int callsAfterWidget = widgetElideCalls;
    const QFontMetrics metrics(tabs.font());
    (void)metrics.elidedText(tabSource, Qt::ElideRight, 40);
    if (widgetElideCalls != callsAfterWidget) return 18;
    const auto restore = HoudiniChineseImports::patchModule(
        widgets, reinterpret_cast<void *>(&probeWidgetElide),
        reinterpret_cast<void *>(originalWidgetElide));
    if (!restore.complete() || restore.patched == 0) return 19;

    std::cout << "PASS UI widget/cache and Qt6Widgets metrics permitted; "
                 "image/scene export and host metrics denied; widget elision "
                 "stays UI-local\n";
    return 0;
}
