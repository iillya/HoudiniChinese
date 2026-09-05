// Exercise the actual display adapters with callable originals, without
// installing any hooks or starting a Houdini UI. DllMain is not an EXE entry.
#include "../../source/hook.cpp"
#include <QtGui/QImage>
#include <cassert>
#include <iostream>

namespace {
QString measured;
int measuredLength = -2;
int nativeAdvance(const QFontMetrics *font, const QString &text, int length) {
    measured = text;
    measuredLength = length;
    return font->horizontalAdvance(text, length);
}
qreal nativeAdvanceF(const QFontMetricsF *font, const QString &text, int length) {
    measured = text;
    measuredLength = length;
    return font->horizontalAdvance(text, length);
}
QString drawn;
void nativeLayoutDraw(const QTextLayout *layout, QPainter *, const QPointF &,
                      const QList<QTextLayout::FormatRange> &, const QRectF &) {
    drawn = layout->text();
}
bool editableDrawn = false;
void nativeEditableDraw(QGraphicsTextItem *item, QPainter *,
                        const QStyleOptionGraphicsItem *, QWidget *) {
    editableDrawn = true;
    assert(g_inDisplayTranslation);
    assert(displayTranslation(item->toPlainText()).isEmpty());
}
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    const QString english = QStringLiteral("File");
    const QString chinese = QStringLiteral("文件");
    const auto hash = dictionaryHashBytes("File");
    g_dictionaryEntries.push_back({hash, "File", "文件"});
    g_dictionaryIndex.emplace(hash, 0);
    g_dictionaryReady.store(true);
    g_fmHAdv = &nativeAdvance;
    g_fmfHAdv = &nativeAdvanceF;
    QFontMetrics font(app.font());
    QFontMetricsF fontF(app.font());
    for (int length : {0, 1, 3}) {
        assert(hookedFontHAdv(&font, english, length) ==
               font.horizontalAdvance(english, length));
        assert(measured == english && measuredLength == length);
        assert(hookedFontFHAdv(&fontF, english, length) ==
               fontF.horizontalAdvance(english, length));
        assert(measured == english && measuredLength == length);
    }
    const int expected = font.horizontalAdvance(chinese) +
                         font.horizontalAdvance(QStringLiteral("中"));
    assert(hookedFontHAdv(&font, english, -1) == expected);
    assert(hookedFontHAdv(&font, english, static_cast<int>(english.size())) == expected);

    QImage image(400, 100, QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&image);
    QTextLayout layout(english, app.font(), &image);
    layout.beginLayout();
    layout.createLine().setLineWidth(300);
    layout.endLayout();
    g_qtextLayoutDraw = &nativeLayoutDraw;
    hookedQTextLayoutDraw(&layout, &painter, {}, {}, {});
    assert(drawn == chinese && layout.text() == english);
    layout.setPreeditArea(0, QStringLiteral("x"));
    hookedQTextLayoutDraw(&layout, &painter, {}, {}, {});
    assert(drawn == english);
    layout.setPreeditArea(-1, {});
    QTextLayout::FormatRange selection;
    selection.length = 1;
    hookedQTextLayoutDraw(&layout, &painter, {}, {selection}, {});
    assert(drawn == english);

    QLineEdit editor;
    editor.setText(english);
    assert(displayTranslationForDevice(&editor, english).isEmpty());
    QGraphicsTextItem editable(english);
    editable.setTextInteractionFlags(Qt::TextEditorInteraction);
    g_graphicsTextPaint = &nativeEditableDraw;
    hookedGraphicsTextPaint(&editable, &painter, nullptr, nullptr);
    assert(editableDrawn && editable.toPlainText() == english);
    assert(!g_inDisplayTranslation && displayTranslation(english) == chinese);

    g_enabled.store(false);
    // Disabled mode must return before inspecting or converting native bytes.
    const auto *unreadable = reinterpret_cast<const char *>(std::uintptr_t{1});
    assert(translateTextToUtf8(unreadable).empty());
    assert(translateTextRangeToUtf8(unreadable, nullptr).empty());
    NativeTranslatedTextRange range;
    assert(!translatedUtf8TextRange(unreadable, nullptr, true, range));
    std::cout << "display_hooks_test: passed (no hook installation)\n";
}
