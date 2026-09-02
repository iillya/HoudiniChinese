// Houdini pure display-layer translation engine.
// Source text remains in the host control/model; hooks replace only temporary
// paint and measurement arguments. Runtime capabilities are resolved from the
// Qt and Houdini DLLs already loaded by the host.
#include <QtCore/QCoreApplication>
#include <QtCore/QAbstractEventDispatcher>
#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QByteArray>
#include <QtCore/QEvent>
#include <QtCore/QTimer>
#include <QtCore/QFile>
#include <QtCore/QDir>
#include <QtCore/QHash>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>
#include <QtCore/QString>
#include <QtCore/QPointer>
#include <QtCore/QThread>
#include <QtCore/QVariant>
#include <QtCore/QList>
#include <QtCore/QUrl>
#include <QtGui/QPainter>
#include <QtGui/QFontMetrics>
#include <QtGui/QFontMetricsF>
#include <QtGui/QTextOption>
#include <QtGui/QColor>
#include <QtGui/QStaticText>
#include <QtGui/QTextLayout>
#include <QtGui/QTextItem>
#include <QtGui/QPalette>
#include <QtGui/QWindow>
#include <QtGui/QMouseEvent>
#include <QtGui/QDesktopServices>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCommonStyle>
#include <QtWidgets/QLayout>
#include <QtWidgets/QWidget>
#include <QtWidgets/QGraphicsSimpleTextItem>
#include <QtWidgets/QGraphicsTextItem>
#include <QtWidgets/QStyleOptionGraphicsItem>
#include <QtWidgets/QStyle>
#include <QtWidgets/QStylePainter>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QAbstractSpinBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QPlainTextEdit>

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include "hook_lifecycle.h"
#include "hotkey_settings.h"
#include "detours/detours.h"

#include <UI/UI_Event.h>
#include <UT/UT_StringHolder.h>

#include <cwchar>
#include <cstring>
#include <vector>
#include <atomic>
#include <memory>
#include <utility>

namespace {

// Release builds intentionally perform no file I/O. Keep failure annotations
// at their call sites without evaluating their arguments or producing logs.
#define hookLog(...) ((void)0)

// 英文原文 -> 中文 （精确匹配）
QHash<QString, QString> g_translations;
std::atomic_bool g_enabled{true};
bool g_hooksInstalled = false;
HMODULE g_moduleHandle = nullptr;

// Development phase: mark every eligible English string that reaches a paint
// hook. Formal dictionary lookup remains compiled in but is not activated yet.
constexpr bool kCoverageMarkerMode = true;

int g_toggleKey = HoudiniChineseHotkey::kDefaultKey;
bool g_hotkeyDialogOpen = false;
QPointer<HoudiniChineseHotkeyDialog> g_hotkeyDialog;
QString g_hotkeyConfigPath;

void forceMainWindowRepaint();
void refreshLanguageDisplay();
void toggleLanguage();
void openHotkeyDialog();

bool isSupportedGuiHost() {
    wchar_t path[32768] = {};
    const DWORD length = GetModuleFileNameW(
        nullptr, path, static_cast<DWORD>(std::size(path)));
    if (!length || length >= std::size(path))
        return false;
    const wchar_t *name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return _wcsicmp(name, L"houdini.exe") == 0 ||
           _wcsicmp(name, L"houdinifx.exe") == 0 ||
           _wcsicmp(name, L"houdinicore.exe") == 0;
}

// Merge translations/*_zh.json files next to the plug-in DLL.
// Format: { "translations": { "English": "中文", ... } }
bool loadTranslationsFromJson(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    const QJsonObject root = doc.object();
    const QJsonValue trans = root.value(QLatin1String("translations"));
    if (!trans.isObject())
        return false;
    const QJsonObject entries = trans.toObject();
    bool any = false;
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (!it.value().isString())
            continue;
        const QString key = it.key();
        const QString value = it.value().toString();
        if (key.isEmpty() || value.isEmpty())
            continue;
        g_translations.insert(key, value);
        any = true;
    }
    return any;
}

bool containsCjk(const QString &text) {
    for (QChar ch : text) {
        const ushort uc = ch.unicode();
        if ((uc >= 0x4E00 && uc <= 0x9FFF) ||
            (uc >= 0x3400 && uc <= 0x4DBF) ||
            (uc >= 0x3000 && uc <= 0x303F) ||
            (uc >= 0xFF00 && uc <= 0xFFEF))
            return true;
    }
    return false;
}

// Exact lookup with mnemonic (&) and modified-state (*) normalization.
QString lookupTranslation(const QString &text) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty() || containsCjk(trimmed))
        return {};
    auto exact = g_translations.constFind(trimmed);
    if (exact != g_translations.constEnd())
        return exact.value();
    QString key = trimmed;
    QString stateSuffix;
    if (key.endsWith(QLatin1Char('*'))) {
        key.chop(1);
        key = key.trimmed();
        stateSuffix = QStringLiteral("*");
    }
    if (key.contains(QLatin1Char('&')))
        key.remove(QLatin1Char('&'));
    auto found = g_translations.constFind(key);
    if (found != g_translations.constEnd())
        return found.value() + stateSuffix;
    return {};
}

bool isFocusedEditValue(const QString &text);
std::atomic<bool> g_editingActive{false};
QPointer<QWidget> g_editingWidget;
QList<QPointer<QWindow>> g_nodeInfoWindows;
thread_local bool g_allowHoudiniUiText = false;

bool isHoudiniEditorTextCall() {
    HMODULE ui = GetModuleHandleW(L"libUI.dll");
    if (!ui)
        return false;

    // UI_Text is Houdini's private editable-text renderer. Resolve exported
    // method boundaries instead of relying on ASLR-dependent addresses.
    static const uintptr_t measureBegin = reinterpret_cast<uintptr_t>(GetProcAddress(ui,
        "?getPreferredSizes@UI_Text@@UEAAXAEAH00000@Z"));
    static const uintptr_t measureEnd = reinterpret_cast<uintptr_t>(GetProcAddress(ui,
        "?initialize@UI_Text@@AEAAXPEBDW4UI_Justification@@AEBVUI_Color@@@Z"));
    static const uintptr_t paintBegin = reinterpret_cast<uintptr_t>(GetProcAddress(ui,
        "?paintLineWithColoring@UI_Text@@AEBAXAEAVQStylePainter@@AEBVQPointF@@AEBVUT_StringView@@H_NAEBVQPalette@@AEBVQFontMetricsF@@3@Z"));
    static const uintptr_t paintEnd = reinterpret_cast<uintptr_t>(GetProcAddress(ui,
        "?paintWrappedText@UI_Text@@AEBAXAEAVQStylePainter@@AEBVQRect@@AEBVUT_StringView@@AEBVQPalette@@AEBVQFontMetricsF@@_N@Z"));
    if (!measureBegin || !measureEnd || !paintBegin || !paintEnd)
        return false;

    void *frames[20] = {};
    const USHORT count = CaptureStackBackTrace(1, 20, frames, nullptr);
    for (USHORT i = 0; i < count; ++i) {
        const uintptr_t address = reinterpret_cast<uintptr_t>(frames[i]);
        if ((address >= measureBegin && address < measureEnd) ||
            (address >= paintBegin && address < paintEnd))
            return true;
    }
    return false;
}

QString displayTranslation(const QString &text) {
    // These are stable internal identifiers for the two native menu-bar
    // actions. Their visible labels must remain mapped in both language modes,
    // otherwise disabling translation exposes the long identifiers and leaves
    // native layout measurement out of sync with painting.
    const QString menuText = text.trimmed();
    if (menuText == QStringLiteral("HoudiniChineseLanguageMenu"))
        return QStringLiteral("中/英");
    if (menuText == QStringLiteral("HoudiniChineseToggleLanguage"))
        return QStringLiteral("切换中/英");
    if (menuText == QStringLiteral("HoudiniChineseAuthorLink"))
        return QStringLiteral("Bilibili 神说要凑数汉化");

    if (!g_enabled.load(std::memory_order_acquire))
        return {};
    // UI_Text owns Houdini's editable parameter strings. They are user data,
    // not UI labels, so keep them verbatim in both focused and unfocused states.
    if (!g_allowHoudiniUiText && isHoudiniEditorTextCall())
        return {};
    // This common boundary also covers Houdini's native RE/RV text renderer.
    // Exclude only text belonging to the currently focused editor; unrelated
    // labels must remain translated while the user is typing.
    const bool focusedEditValue = isFocusedEditValue(text);
    if (focusedEditValue)
        return {};
    if (text.isEmpty())
        return {};
    const QString trimmed = text.trimmed();
    if (trimmed.size() <= 1)
        return {};

    if (containsCjk(trimmed))
        return {};

    if (kCoverageMarkerMode) {
        bool numericValue = true;
        bool hasAsciiLetter = false;
        for (QChar ch : trimmed) {
            const ushort code = ch.unicode();
            if (code < 128 && ch.isLetter())
                hasAsciiLetter = true;
            if (ch.isDigit() || ch == QLatin1Char('.') ||
                ch == QLatin1Char(',') || ch == QLatin1Char('%') ||
                ch == QLatin1Char('-') || ch == QLatin1Char('+') ||
                ch == QLatin1Char('e') || ch == QLatin1Char('E') ||
                ch.isSpace()) {
                continue;
            }
            numericValue = false;
        }
        if (numericValue || !hasAsciiLetter)
            return {};

        // Do not require the first character to be a letter. Labels such as
        // "3D Camera" and "2D Pan & Zoom" are valid coverage targets.
        return QStringLiteral("汉 ") + trimmed;
    }

    return lookupTranslation(text);
}

// User-entered text is data, not a UI label. Protect all standard editable
// widgets and Houdini's private input-method based editors.
// 只要某个可编辑输入框获得焦点（用户正在输入），就暂时停用翻译：有些输入
// 控件绘制文本时 QPainter::device() 不是该控件（如离屏缓冲），单靠控件判断
// 会漏，这里用焦点作兜底 —— 输入中不翻译。
bool isEditableInputWidget(const QWidget *w) {
    if (!w)
        return false;
    if (qobject_cast<const QLineEdit *>(w))
        return true;
    if (qobject_cast<const QAbstractSpinBox *>(w))
        return true;
    if (const auto *cb = qobject_cast<const QComboBox *>(w))
        return cb->isEditable();
    if (const auto *te = qobject_cast<const QTextEdit *>(w))
        return !te->isReadOnly();
    if (const auto *pe = qobject_cast<const QPlainTextEdit *>(w))
        return !pe->isReadOnly();
    return false;
}

// Use the paint device as widget context when the Qt paint path exposes it.
bool isFocusedEditValue(const QString &text) {
    if (text.isEmpty())
        return false;
    QApplication *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    // QSG hooks may run on the render thread. QWidget focus and input-method
    // queries are GUI-thread-only, so never access them from that thread.
    if (!app || QThread::currentThread() != app->thread())
        return g_editingActive.load(std::memory_order_acquire);
    QWidget *fw = app->focusWidget();
    if (!fw)
        fw = g_editingWidget;
    if (!fw)
        return false;
    // Qt may paint an editor value in several runs (selection, preedit text,
    // password echo, etc.), so equality with the complete value is too strict.
    // Treat a non-empty painted run contained in the editor value as user data.
    const auto isValueRun = [&text](const QString &value) {
        return !text.isEmpty() && !value.isEmpty() &&
               (value == text || value.contains(text));
    };
    for (QWidget *w = fw; w; w = w->parentWidget()) {
        if (const auto *le = qobject_cast<const QLineEdit *>(w))
            if (isValueRun(le->text())) return true;
        if (const auto *sp = qobject_cast<const QAbstractSpinBox *>(w))
            if (isValueRun(sp->text())) return true;
        if (const auto *te = qobject_cast<const QTextEdit *>(w))
            if (!te->isReadOnly() && isValueRun(te->toPlainText())) return true;
        if (const auto *pe = qobject_cast<const QPlainTextEdit *>(w))
            if (!pe->isReadOnly() && isValueRun(pe->toPlainText())) return true;
        if (const auto *cb = qobject_cast<const QComboBox *>(w))
            if (cb->isEditable() && isValueRun(cb->currentText())) return true;

        // Houdini's parameter editor is a private QWidget rather than a
        // QLineEdit. Its input-method queries are the stable public boundary.
        const QVariant surrounding = w->inputMethodQuery(Qt::ImSurroundingText);
        if (surrounding.isValid() && isValueRun(surrounding.toString()))
            return true;
        const QVariant selection = w->inputMethodQuery(Qt::ImCurrentSelection);
        if (selection.isValid() && isValueRun(selection.toString()))
            return true;
    }
    // 焦点可能是含输入框的容器：检查其子级 QLineEdit / QTextEdit 内容是否等于
    // 正在绘制的文本（即该输入框的值），是则跳过。
    // 自定义输入控件（标注等）：用输入法上下文文本取当前内容进行匹配。
    return false;
}

QString displayTranslationForDevice(QPaintDevice *dev, const QString &text) {
    QWidget *w = dev ? dynamic_cast<QWidget *>(dev) : nullptr;
    if (isEditableInputWidget(w))
        return {};
    if (w && g_editingActive && w == g_editingWidget)
        return {};   // 画笔设备就是当前焦点输入控件 → 画的必是该输入框内容
    if (isFocusedEditValue(text))
        return {};
    return displayTranslation(text);
}

// Font-metric hooks measure the translated display string without modifying
// the source. One CJK glyph of padding prevents labels touching their edge.
typedef int (__cdecl *FmHAdv)(const QFontMetrics *, const QString &, int);
typedef void *(__cdecl *FmBRectRaw)(const QFontMetrics *self, QRect *result,
                                    const QString &text);
typedef void *(__cdecl *FmBRectRectRaw)(const QFontMetrics *self, QRect *result,
                                        const QRect &rect, int flags,
                                        const QString &text, int tabstops,
                                        int *tabarray);
typedef void *(__cdecl *FmBRectXYWHRaw)(const QFontMetrics *self, QRect *result,
                                        int x, int y, int w, int h, int flags,
                                        const QString &text, int tabstops,
                                        int *tabarray);
typedef void *(__cdecl *FmSizeRaw)(const QFontMetrics *self, QSize *result,
                                   int flags, const QString &text, int tabstops,
                                   int *tabarray);
typedef void *(__cdecl *FmTBRectRaw)(const QFontMetrics *self, QRect *result,
                                     const QString &text);
typedef void *(__cdecl *FmElideRaw)(const QFontMetrics *self, QString *result,
                                    const QString &text, Qt::TextElideMode mode,
                                    int width, int flags);

typedef qreal (__cdecl *FmFHAdv)(const QFontMetricsF *, const QString &, int);
typedef void *(__cdecl *FmFBRectRaw)(const QFontMetricsF *self, QRectF *result,
                                     const QString &text);
typedef void *(__cdecl *FmFBRectRectRaw)(const QFontMetricsF *self, QRectF *result,
                                         const QRectF &rect, int flags,
                                         const QString &text, int tabstops,
                                         int *tabarray);
typedef void *(__cdecl *FmFSizeRaw)(const QFontMetricsF *self, QSizeF *result,
                                    int flags, const QString &text, int tabstops,
                                    int *tabarray);
typedef void *(__cdecl *FmFTBRectRaw)(const QFontMetricsF *self, QRectF *result,
                                      const QString &text);
typedef void *(__cdecl *FmFElideRaw)(const QFontMetricsF *self, QString *result,
                                     const QString &text, Qt::TextElideMode mode,
                                     qreal width, int flags);

FmHAdv g_fmHAdv = nullptr;
FmBRectRaw g_fmBRect = nullptr;
FmBRectRectRaw g_fmBRectRect = nullptr;
FmBRectXYWHRaw g_fmBRectXYWH = nullptr;
FmSizeRaw g_fmSize = nullptr;
FmTBRectRaw g_fmTBRect = nullptr;
FmElideRaw g_fmElide = nullptr;
FmFHAdv g_fmfHAdv = nullptr;
FmFBRectRaw g_fmfBRect = nullptr;
FmFBRectRectRaw g_fmfBRectRect = nullptr;
FmFSizeRaw g_fmfSize = nullptr;
FmFTBRectRaw g_fmfTBRect = nullptr;
FmFElideRaw g_fmfElide = nullptr;
bool g_fontHooksInstalled = false;
bool g_fontMeasureReady = false;

QString measureText(const QString &text) {
    // Cursor placement and selection geometry use the same font metrics calls.
    // Translating here while drawText is excluded still corrupts editor layout.
    if (isFocusedEditValue(text))
        return {};
    return displayTranslation(text);
}

int cjkPad(const QFontMetrics *fm) {
    if (g_fmHAdv) {
        const int w = g_fmHAdv(fm, QStringLiteral("中"), -1);
        if (w > 0) return w;
    }
    return fm->height();
}
qreal cjkPadF(const QFontMetricsF *fm) {
    if (g_fmfHAdv) {
        const qreal w = g_fmfHAdv(fm, QStringLiteral("中"), -1);
        if (w > 0) return w;
    }
    return fm->height();
}

int hookedFontHAdv(const QFontMetrics *fm, const QString &text, int len) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    const int effectiveLength = tr.isEmpty() ? len : -1;
    if (g_fmHAdv) return g_fmHAdv(fm, t, effectiveLength) +
        (tr.isEmpty() ? 0 : cjkPad(fm));
    return 0;
}
void *hookedFontBRect(const QFontMetrics *fm, QRect *result, const QString &text) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (g_fmBRect) g_fmBRect(fm, result, t);
    if (!tr.isEmpty()) result->setWidth(result->width() + cjkPad(fm));
    return result;
}
void *hookedFontBRectRect(const QFontMetrics *fm, QRect *result, const QRect &r,
                          int flags, const QString &text, int tabstops,
                          int *tabarray) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (g_fmBRectRect) g_fmBRectRect(fm, result, r, flags, t, tabstops, tabarray);
    if (!tr.isEmpty()) result->setWidth(result->width() + cjkPad(fm));
    return result;
}
void *hookedFontBRectXYWH(const QFontMetrics *fm, QRect *result, int x, int y,
                          int w, int h, int flags, const QString &text,
                          int tabstops, int *tabarray) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (g_fmBRectXYWH) g_fmBRectXYWH(fm, result, x, y, w, h, flags, t,
                                     tabstops, tabarray);
    if (!tr.isEmpty()) result->setWidth(result->width() + cjkPad(fm));
    return result;
}
void *hookedFontSize(const QFontMetrics *fm, QSize *result, int flags,
                     const QString &text, int tabstops, int *tabarray) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (g_fmSize) g_fmSize(fm, result, flags, t, tabstops, tabarray);
    if (!tr.isEmpty()) result->setWidth(result->width() + cjkPad(fm));
    return result;
}
void *hookedFontTBRect(const QFontMetrics *fm, QRect *result, const QString &text) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (g_fmTBRect) g_fmTBRect(fm, result, t);
    if (!tr.isEmpty()) result->setWidth(result->width() + cjkPad(fm));
    return result;
}
void *hookedFontElide(const QFontMetrics *fm, QString *result, const QString &text,
                      Qt::TextElideMode mode, int width, int flags) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (g_fmElide) g_fmElide(fm, result, t, mode, width, flags);
    else *result = t;
    return result;
}

qreal hookedFontFHAdv(const QFontMetricsF *fm, const QString &text, int len) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    const int effectiveLength = tr.isEmpty() ? len : -1;
    if (g_fmfHAdv) return g_fmfHAdv(fm, t, effectiveLength) +
        (tr.isEmpty() ? 0 : cjkPadF(fm));
    return 0;
}
void *hookedFontFBRect(const QFontMetricsF *fm, QRectF *result, const QString &text) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (g_fmfBRect) g_fmfBRect(fm, result, t);
    if (!tr.isEmpty()) result->setWidth(result->width() + cjkPadF(fm));
    return result;
}
void *hookedFontFBRectRect(const QFontMetricsF *fm, QRectF *result, const QRectF &r,
                           int flags, const QString &text, int tabstops,
                           int *tabarray) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (g_fmfBRectRect) g_fmfBRectRect(fm, result, r, flags, t, tabstops, tabarray);
    if (!tr.isEmpty()) result->setWidth(result->width() + cjkPadF(fm));
    return result;
}
void *hookedFontFSize(const QFontMetricsF *fm, QSizeF *result, int flags,
                      const QString &text, int tabstops, int *tabarray) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (g_fmfSize) g_fmfSize(fm, result, flags, t, tabstops, tabarray);
    if (!tr.isEmpty()) result->setWidth(result->width() + cjkPadF(fm));
    return result;
}
void *hookedFontFTBRect(const QFontMetricsF *fm, QRectF *result, const QString &text) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (g_fmfTBRect) g_fmfTBRect(fm, result, t);
    if (!tr.isEmpty()) result->setWidth(result->width() + cjkPadF(fm));
    return result;
}
void *hookedFontFElide(const QFontMetricsF *fm, QString *result, const QString &text,
                       Qt::TextElideMode mode, qreal width, int flags) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (g_fmfElide) g_fmfElide(fm, result, t, mode, width, flags);
    else *result = t;
    return result;
}

// QPainter::drawText overloads used by Houdini's Qt 6 build.
using DrawPoint = void (*)(QPainter *, const QPoint &, const QString &);
using DrawPointF = void (*)(QPainter *, const QPointF &, const QString &);
using DrawPointF2 = void (*)(QPainter *, const QPointF &, const QString &, int, int);
using DrawRect = void (*)(QPainter *, const QRect &, int, const QString &, QRect *);
using DrawRectFOption = void (*)(QPainter *, const QRectF &, const QString &, const QTextOption &);
using DrawRectFAlign = void (*)(QPainter *, const QRectF &, int, const QString &, QRectF *);
using DrawXY = void (*)(QPainter *, int, int, const QString &);
using DrawXYWH = void (*)(QPainter *, int, int, int, int, int, const QString &, QRect *);

DrawPoint g_drawPoint = nullptr;
DrawPointF g_drawPointF = nullptr;
DrawPointF2 g_drawPointF2 = nullptr;
DrawRect g_drawRect = nullptr;
DrawRectFOption g_drawRectFOption = nullptr;
DrawRectFAlign g_drawRectFAlign = nullptr;
DrawXY g_drawXY = nullptr;
DrawXYWH g_drawXYWH = nullptr;

// Houdini's native UI frequently calls QStyle::drawItemText directly from
// libUI.dll. Those labels and list entries never pass through the public
// QPainter::drawText imports that are hooked below. Intercept this final style
// painting boundary and substitute only the QString argument; the widget,
// model and Houdini resource remain untouched.
using StyleDrawItemText = void (*)(const QStyle *, QPainter *, const QRect &,
                                   int, const QPalette &, bool,
                                   const QString &, QPalette::ColorRole);
StyleDrawItemText g_styleDrawItemText = nullptr;
StyleDrawItemText g_styleDrawItemTextVtableOriginal = nullptr;

void hookedStyleDrawItemText(const QStyle *self, QPainter *painter,
                             const QRect &rect, int flags,
                             const QPalette &palette, bool enabled,
                             const QString &text,
                             QPalette::ColorRole role) {
    const bool previous = g_allowHoudiniUiText;
    g_allowHoudiniUiText = true;
    const QString translated = displayTranslationForDevice(
        painter ? painter->device() : nullptr, text);
    g_allowHoudiniUiText = previous;

    QPalette displayPalette = palette;
    if (enabled &&
        (text.trimmed() == QStringLiteral("HoudiniChineseAuthorLink") ||
         text.trimmed() ==
             QStringLiteral("Bilibili 神说要凑数汉化") ||
         translated.trimmed() ==
             QStringLiteral("Bilibili 神说要凑数汉化"))) {
        const QColor linkColor(0x66, 0xAA, 0xFF);
        displayPalette.setColor(QPalette::WindowText, linkColor);
        displayPalette.setColor(QPalette::ButtonText, linkColor);
        displayPalette.setColor(QPalette::Text, linkColor);
        displayPalette.setColor(QPalette::Link, linkColor);
    }

    StyleDrawItemText original = g_styleDrawItemTextVtableOriginal
        ? g_styleDrawItemTextVtableOriginal : g_styleDrawItemText;
    if (original)
        original(self, painter, rect, flags, displayPalette, enabled,
                 translated.isEmpty() ? text : translated, role);
}

// QTextLayout::draw is the actual text painting path used by Qt item views and
// rich text controls. Keep model text untouched and rebuild only the temporary
// layout passed to the paint operation.
using QTextLayoutDrawFn = void (*)(const QTextLayout *, QPainter *,
                                   const QPointF &,
                                   const QList<QTextLayout::FormatRange> &,
                                   const QRectF &);
QTextLayoutDrawFn g_qtextLayoutDraw = nullptr;

void hookedQTextLayoutDraw(const QTextLayout *self, QPainter *painter,
                           const QPointF &pos,
                           const QList<QTextLayout::FormatRange> &selections,
                           const QRectF &clip) {
    if (!self || !painter || !g_qtextLayoutDraw)
        return;
    // Selection ranges use offsets in the source string. Translating a selected
    // layout could invalidate those ranges, so preserve it verbatim.
    if (!selections.isEmpty()) {
        g_qtextLayoutDraw(self, painter, pos, selections, clip);
        return;
    }

    const QString source = self->text();
    const QString translated = displayTranslation(source);
    if (translated.isEmpty()) {
        g_qtextLayoutDraw(self, painter, pos, selections, clip);
        return;
    }
    QTextLayout layout(translated, self->font(), painter->device());
    layout.setTextOption(self->textOption());
    layout.beginLayout();
    const int sourceLineCount = (std::max)(1, self->lineCount());
    for (int i = 0; i < sourceLineCount; ++i) {
        QTextLine line = layout.createLine();
        if (!line.isValid())
            break;
        if (i < self->lineCount()) {
            const QTextLine sourceLine = self->lineAt(i);
            line.setLineWidth(sourceLine.width());
            line.setPosition(sourceLine.position());
        }
    }
    layout.endLayout();
    g_qtextLayoutDraw(&layout, painter, pos, {}, clip);
}

bool isAuthorLinkPaintText(const QString &source, const QString &display) {
    const QString sourceText = source.trimmed();
    const QString displayText = display.trimmed();
    return sourceText == QStringLiteral("HoudiniChineseAuthorLink") ||
           sourceText == QStringLiteral("Bilibili 神说要凑数汉化") ||
           displayText == QStringLiteral("Bilibili 神说要凑数汉化");
}

template <typename Draw>
void drawWithAuthorLinkColor(QPainter *painter, const QString &source,
                             const QString &display, Draw &&draw) {
    if (!painter || !isAuthorLinkPaintText(source, display)) {
        draw();
        return;
    }
    painter->save();
    painter->setPen(QColor(0x66, 0xAA, 0xFF));
    draw();
    painter->restore();
}

void hookedDrawPoint(QPainter *p, const QPoint &pt, const QString &text) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    const QString display = t.isEmpty() ? text : t;
    drawWithAuthorLinkColor(p, text, display,
        [&] { g_drawPoint(p, pt, display); });
}
void hookedDrawPointF(QPainter *p, const QPointF &pt, const QString &text) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    const QString display = t.isEmpty() ? text : t;
    drawWithAuthorLinkColor(p, text, display,
        [&] { g_drawPointF(p, pt, display); });
}
void hookedDrawPointF2(QPainter *p, const QPointF &pt, const QString &text, int flags, int just) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    const QString display = t.isEmpty() ? text : t;
    drawWithAuthorLinkColor(p, text, display,
        [&] { g_drawPointF2(p, pt, display, flags, just); });
}
void hookedDrawRect(QPainter *p, const QRect &r, int flags, const QString &text, QRect *br) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    const QString display = t.isEmpty() ? text : t;
    drawWithAuthorLinkColor(p, text, display,
        [&] { g_drawRect(p, r, flags, display, br); });
}
void hookedDrawRectFOption(QPainter *p, const QRectF &r, const QString &text, const QTextOption &opt) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    const QString display = t.isEmpty() ? text : t;
    drawWithAuthorLinkColor(p, text, display,
        [&] { g_drawRectFOption(p, r, display, opt); });
}
void hookedDrawRectFAlign(QPainter *p, const QRectF &r, int flags, const QString &text, QRectF *br) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    const QString display = t.isEmpty() ? text : t;
    drawWithAuthorLinkColor(p, text, display,
        [&] { g_drawRectFAlign(p, r, flags, display, br); });
}
void hookedDrawXY(QPainter *p, int x, int y, const QString &text) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    const QString display = t.isEmpty() ? text : t;
    drawWithAuthorLinkColor(p, text, display,
        [&] { g_drawXY(p, x, y, display); });
}
void hookedDrawXYWH(QPainter *p, int x, int y, int w, int h, int flags, const QString &text, QRect *br) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    const QString display = t.isEmpty() ? text : t;
    drawWithAuthorLinkColor(p, text, display,
        [&] { g_drawXYWH(p, x, y, w, h, flags, display, br); });
}

// Network editor labels may paint through QGraphics text items instead of the
// public QPainter::drawText imports. Paint a temporary translated item while
// preserving the original item's data and alignment.
using GraphicsSimpleTextPaint = void (*)(QGraphicsSimpleTextItem *, QPainter *,
                                         const QStyleOptionGraphicsItem *, QWidget *);
using GraphicsTextPaint = void (*)(QGraphicsTextItem *, QPainter *,
                                   const QStyleOptionGraphicsItem *, QWidget *);

GraphicsSimpleTextPaint g_graphicsSimpleTextPaint = nullptr;
GraphicsTextPaint g_graphicsTextPaint = nullptr;

void hookedGraphicsSimpleTextPaint(QGraphicsSimpleTextItem *self, QPainter *painter,
                                   const QStyleOptionGraphicsItem *option,
                                   QWidget *widget) {
    if (!self || !painter || !g_graphicsSimpleTextPaint) {
        if (g_graphicsSimpleTextPaint)
            g_graphicsSimpleTextPaint(self, painter, option, widget);
        return;
    }
    const QString display = displayTranslation(self->text());
    if (display.isEmpty()) {
        g_graphicsSimpleTextPaint(self, painter, option, widget);
        return;
    }
    QGraphicsSimpleTextItem translatedItem(display);
    translatedItem.setFont(self->font());
    translatedItem.setBrush(self->brush());
    translatedItem.setPen(self->pen());
    // Preserve the original text item's horizontal center.
    const qreal sourceWidth = self->boundingRect().width();
    const qreal displayWidth = translatedItem.boundingRect().width();
    painter->save();
    painter->translate((sourceWidth - displayWidth) * 0.5, 0.0);
    translatedItem.paint(painter, option, widget);
    painter->restore();
}

void hookedGraphicsTextPaint(QGraphicsTextItem *self, QPainter *painter,
                             const QStyleOptionGraphicsItem *option,
                             QWidget *widget) {
    if (!self || !painter || !g_graphicsTextPaint) {
        if (g_graphicsTextPaint)
            g_graphicsTextPaint(self, painter, option, widget);
        return;
    }
    const QString display = displayTranslation(self->toPlainText());
    if (display.isEmpty()) {
        g_graphicsTextPaint(self, painter, option, widget);
        return;
    }
    QGraphicsTextItem translatedItem(display);
    translatedItem.setFont(self->font());
    translatedItem.setDefaultTextColor(self->defaultTextColor());
    const qreal sourceWidth = self->boundingRect().width();
    const qreal displayWidth = translatedItem.boundingRect().width();
    painter->save();
    painter->translate((sourceWidth - displayWidth) * 0.5, 0.0);
    translatedItem.paint(painter, option, widget);
    painter->restore();
}

// Network editor static-text paint path.
using DrawStaticTextPF = void (*)(QPainter *, const QPointF &, const QStaticText &);
using DrawStaticTextP  = void (*)(QPainter *, const QPoint &, const QStaticText &);

DrawStaticTextPF g_drawStaticTextPF = nullptr;

void hookedDrawStaticText(QPainter *p, const QPointF &pos, const QStaticText &st) {
    if (!p || !g_drawStaticTextPF) {
        if (g_drawStaticTextPF)
            g_drawStaticTextPF(p, pos, st);
        return;
    }
    const QString original = st.text();
    const QString tr = displayTranslation(original);
    if (tr.isEmpty()) {
        g_drawStaticTextPF(p, pos, st);
        return;
    }
    QStaticText out(tr);
    out.setTextFormat(st.textFormat());
    out.setTextWidth(st.textWidth());
    out.setTextOption(st.textOption());
    p->save();
    g_drawStaticTextPF(p, pos, out);
    p->restore();
}

// ---------------------------------------------------------------------------
// IAT hook：替换所有已加载模块导入表里指向 drawText 的槽
// ---------------------------------------------------------------------------
struct ImportHookSlot {
    void **slot = nullptr;
    void *original = nullptr;
    void *replacement = nullptr;
};
std::vector<ImportHookSlot> g_hookSlots;

std::vector<HMODULE> loadedModules() {
    std::vector<HMODULE> modules(256);
    DWORD needed = 0;
    for (;;) {
        if (!EnumProcessModules(GetCurrentProcess(), modules.data(),
                                static_cast<DWORD>(modules.size() * sizeof(HMODULE)),
                                &needed))
            return {};
        if (needed <= modules.size() * sizeof(HMODULE)) {
            modules.resize(needed / sizeof(HMODULE));
            return modules;
        }
        modules.resize((needed / sizeof(HMODULE)) + 64);
    }
}

bool replaceImportInModule(HMODULE module, std::vector<ImportHookSlot> &list,
                           void *original, void *replacement) {
    if (!module || !original || !replacement)
        return false;
    auto *base = reinterpret_cast<unsigned char *>(module);
    auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return false;
    const DWORD importRva = nt->OptionalHeader
        .DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!importRva)
        return false;
    bool replaced = false;
    auto *descriptor = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + importRva);
    for (; descriptor->Name; ++descriptor) {
        if (!descriptor->FirstThunk)
            continue;
        auto *thunk = reinterpret_cast<IMAGE_THUNK_DATA *>(base + descriptor->FirstThunk);
        for (; thunk->u1.Function; ++thunk) {
            auto **slot = reinterpret_cast<void **>(&thunk->u1.Function);
            if (*slot != original)
                continue;
            ImportHookSlot hook{slot, original, replacement};
            list.push_back(hook);
            DWORD oldProtection = 0;
            if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &oldProtection)) {
                list.pop_back();
                continue;
            }
            *slot = replacement;
            DWORD ignored = 0;
            VirtualProtect(slot, sizeof(void *), oldProtection, &ignored);
            FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void *));
            replaced = true;
        }
    }
    return replaced;
}

bool replaceImportAllModules(std::vector<ImportHookSlot> &list,
                             void *original, void *replacement) {
    bool any = false;
    for (HMODULE module : loadedModules()) {
        // Avoid self-recursion when a hook builds temporary Qt display data.
        if (module == g_moduleHandle)
            continue;
        if (replaceImportInModule(module, list, original, replacement))
            any = true;
    }
    return any;
}

// ---------------------------------------------------------------------------
// 安装 drawText 钩子（Qt6：GetModuleHandleW(L"Qt6Gui.dll")）// ---------------------------------------------------------------------------
bool installHooks() {
    hookLog("installHooks: entered");
    if (g_hooksInstalled)
        return true;
    HMODULE qtGui = GetModuleHandleW(L"Qt6Gui.dll");
    if (!qtGui) {
        hookLog("installHooks: Qt6Gui.dll NOT loaded");
        return false;
    }
    bool installed = false;
    auto hookOne = [&](const char *sym, void *hookFn, void *&ortSlot) -> bool {
        void *orig = reinterpret_cast<void *>(GetProcAddress(qtGui, sym));
        if (!orig) {
            hookLog("installHooks: SYMBOL NOT FOUND: %s", sym);
            return false;
        }
        ortSlot = orig;
        const bool ok = replaceImportAllModules(g_hookSlots, orig, hookFn);
        hookLog("installHooks: symbol=%s orig=%p slots=%zu ok=%d",
                sym, orig, g_hookSlots.size(), ok ? 1 : 0);
        return ok;
    };
    installed |= hookOne("?drawText@QPainter@@QEAAXAEBVQPoint@@AEBVQString@@@Z",
                         (void *)&hookedDrawPoint, (void *&)g_drawPoint);
    installed |= hookOne("?drawText@QPainter@@QEAAXAEBVQPointF@@AEBVQString@@@Z",
                         (void *)&hookedDrawPointF, (void *&)g_drawPointF);
    installed |= hookOne("?drawText@QPainter@@QEAAXAEBVQPointF@@AEBVQString@@HH@Z",
                         (void *)&hookedDrawPointF2, (void *&)g_drawPointF2);
    installed |= hookOne("?drawText@QPainter@@QEAAXAEBVQRect@@HAEBVQString@@PEAV2@@Z",
                         (void *)&hookedDrawRect, (void *&)g_drawRect);
    installed |= hookOne("?drawText@QPainter@@QEAAXAEBVQRectF@@AEBVQString@@AEBVQTextOption@@@Z",
                         (void *)&hookedDrawRectFOption, (void *&)g_drawRectFOption);
    installed |= hookOne("?drawText@QPainter@@QEAAXAEBVQRectF@@HAEBVQString@@PEAV2@@Z",
                         (void *)&hookedDrawRectFAlign, (void *&)g_drawRectFAlign);
    installed |= hookOne("?drawText@QPainter@@QEAAXHHAEBVQString@@@Z",
                         (void *)&hookedDrawXY, (void *&)g_drawXY);
    installed |= hookOne("?drawText@QPainter@@QEAAXHHHHHAEBVQString@@PEAVQRect@@@Z",
                         (void *)&hookedDrawXYWH, (void *&)g_drawXYWH);
    if (!installed || g_hookSlots.empty())
        return false;
    g_hooksInstalled = true;
    hookLog("HOOKS INSTALLED: %zu slots patched", g_hookSlots.size());
    return true;
}

// ---------------------------------------------------------------------------
// (Re)scan every loaded module and redirect its QPainter::drawText imports.
// Idempotent: replaceImportInModule only rewrites slots that still point at the
// ORIGINAL, so re-running patches any DLL that loaded after the first pass.
// Used by the periodic rescan timer to catch late-loaded Houdini plugin DLLs.
// ---------------------------------------------------------------------------
bool installQTextLayoutDrawHook() {
    HMODULE qtGui = GetModuleHandleW(L"Qt6Gui.dll");
    if (!qtGui)
        return false;
    if (!g_qtextLayoutDraw) {
        g_qtextLayoutDraw = reinterpret_cast<QTextLayoutDrawFn>(GetProcAddress(
            qtGui,
            "?draw@QTextLayout@@QEBAXPEAVQPainter@@AEBVQPointF@@AEBV?$QList@UFormatRange@QTextLayout@@@@AEBVQRectF@@@Z"));
    }
    if (!g_qtextLayoutDraw)
        return false;
    for (HMODULE mod : loadedModules()) {
        if (mod == g_moduleHandle)
            continue;
        replaceImportInModule(mod, g_hookSlots,
                              reinterpret_cast<void *>(g_qtextLayoutDraw),
                              reinterpret_cast<void *>(&hookedQTextLayoutDraw));
    }
    return true;
}

bool installStyleItemTextHook() {
    HMODULE qtWidgets = GetModuleHandleW(L"Qt6Widgets.dll");
    if (!qtWidgets)
        return false;
    if (!g_styleDrawItemText) {
        void *orig = reinterpret_cast<void *>(GetProcAddress(qtWidgets,
            "?drawItemText@QStyle@@UEBAXPEAVQPainter@@AEBVQRect@@HAEBVQPalette@@_NAEBVQString@@W4ColorRole@4@@Z"));
        if (!orig) {
            hookLog("StyleItemTextHook: symbol not found");
            return false;
        }
        g_styleDrawItemText = reinterpret_cast<StyleDrawItemText>(orig);
    }

    // drawItemText is virtual. Determine its ABI slot from a standard
    // QCommonStyle, then patch only that slot in Houdini's existing style.
    // This retains UI_QtPlutoStyle and avoids QApplication::setStyle(), which
    // rebuilds Houdini's private style ownership and can terminate the process.
    if (!QApplication::instance() || !QApplication::style())
        return false;

    QStyle *style = QApplication::style();
    auto **vtable = *reinterpret_cast<void ***>(style);
    QCommonStyle probeStyle;
    auto **probeVtable = *reinterpret_cast<void ***>(&probeStyle);
    if (!vtable || !probeVtable)
        return false;

    MEMORY_BASIC_INFORMATION tableMbi{};
    if (VirtualQuery(probeVtable, &tableMbi, sizeof(tableMbi)) != sizeof(tableMbi))
        return false;
    const auto regionEnd = reinterpret_cast<uintptr_t>(tableMbi.BaseAddress) +
                           static_cast<uintptr_t>(tableMbi.RegionSize);
    const auto tableStart = reinterpret_cast<uintptr_t>(probeVtable);
    const size_t available = regionEnd > tableStart
        ? static_cast<size_t>((regionEnd - tableStart) / sizeof(void *)) : 0;
    const size_t limit = (std::min)(available, size_t{256});
    size_t drawItemTextSlot = limit;
    for (size_t i = 0; i < limit; ++i) {
        if (probeVtable[i] == reinterpret_cast<void *>(g_styleDrawItemText)) {
            drawItemTextSlot = i;
            break;
        }
    }
    if (drawItemTextSlot == limit) {
        hookLog("StyleItemTextHook: probe slot not found");
        return false;
    }

    void **slot = &vtable[drawItemTextSlot];
    if (*slot == reinterpret_cast<void *>(&hookedStyleDrawItemText))
        return true;

    MEMORY_BASIC_INFORMATION codeMbi{};
    const bool executable = *slot &&
        VirtualQuery(*slot, &codeMbi, sizeof(codeMbi)) == sizeof(codeMbi) &&
        (codeMbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                            PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
    if (!executable) {
        hookLog("StyleItemTextHook: target is not executable class=%s slot=%zu",
                style->metaObject() ? style->metaObject()->className() : "?",
                drawItemTextSlot);
        return false;
    }

    g_styleDrawItemTextVtableOriginal =
        reinterpret_cast<StyleDrawItemText>(*slot);
    DWORD oldProtection = 0;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &oldProtection))
        return false;
    *slot = reinterpret_cast<void *>(&hookedStyleDrawItemText);
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(void *), oldProtection, &ignored);
    FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void *));
    g_hookSlots.push_back({slot,
                           reinterpret_cast<void *>(g_styleDrawItemTextVtableOriginal),
                           reinterpret_cast<void *>(&hookedStyleDrawItemText)});
    hookLog("StyleItemTextHook: vtable patched class=%s slot=%zu original=%p",
            style->metaObject() ? style->metaObject()->className() : "?",
            drawItemTextSlot,
            reinterpret_cast<void *>(g_styleDrawItemTextVtableOriginal));
    return true;
}

bool isExecutableAddress(const void *address) {
    if (!address)
        return false;
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(address, &info, sizeof(info)) ||
        info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        return false;
    const DWORD protection = info.Protect & 0xff;
    return protection == PAGE_EXECUTE ||
           protection == PAGE_EXECUTE_READ ||
           protection == PAGE_EXECUTE_READWRITE ||
           protection == PAGE_EXECUTE_WRITECOPY;
}

std::atomic_flag g_detourTransactionLock = ATOMIC_FLAG_INIT;

class DetourTransactionGuard {
public:
    DetourTransactionGuard() {
        while (g_detourTransactionLock.test_and_set(std::memory_order_acquire))
            SwitchToThread();
    }
    ~DetourTransactionGuard() {
        g_detourTransactionLock.clear(std::memory_order_release);
    }
};

template <typename Function>
bool attachInlineHook(Function &original, Function replacement) {
    if (!isExecutableAddress(reinterpret_cast<void *>(original))) {
        original = nullptr;
        return false;
    }
    DetourTransactionGuard transactionGuard;

    std::vector<HANDLE> threads;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    bool ready = snapshot != INVALID_HANDLE_VALUE;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    if (ready && Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID != GetCurrentProcessId() ||
                entry.th32ThreadID == GetCurrentThreadId())
                continue;
            HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME |
                                       THREAD_GET_CONTEXT |
                                       THREAD_SET_CONTEXT |
                                       THREAD_QUERY_INFORMATION,
                                       FALSE, entry.th32ThreadID);
            if (thread)
                threads.push_back(thread);
            // Houdini creates and destroys worker threads continuously during
            // startup. A thread can disappear or reject OpenThread between
            // the snapshot and this call; skip that one instead of cancelling
            // the entire Detours transaction.
        } while (Thread32Next(snapshot, &entry));
    } else {
        ready = false;
    }
    if (snapshot != INVALID_HANDLE_VALUE)
        CloseHandle(snapshot);

    bool installed = false;
    if (ready && DetourTransactionBegin() == NO_ERROR) {
        ready = DetourUpdateThread(GetCurrentThread()) == NO_ERROR;
        for (HANDLE thread : threads) {
            if (DetourUpdateThread(thread) != NO_ERROR)
                ready = false;
        }
        if (ready &&
            DetourAttach(reinterpret_cast<PVOID *>(&original),
                         reinterpret_cast<PVOID>(replacement)) == NO_ERROR) {
            installed = DetourTransactionCommit() == NO_ERROR;
        } else {
            DetourTransactionAbort();
        }
    }
    for (HANDLE thread : threads)
        CloseHandle(thread);
    if (!installed)
        original = nullptr;
    return installed;
}

template <typename Function>
bool attachStartupHook(Function &original, Function replacement) {
    if (!isExecutableAddress(reinterpret_cast<void *>(original))) {
        original = nullptr;
        return false;
    }
    DetourTransactionGuard transactionGuard;
    if (DetourTransactionBegin() != NO_ERROR)
        return false;
    if (DetourUpdateThread(GetCurrentThread()) != NO_ERROR ||
        DetourAttach(reinterpret_cast<PVOID *>(&original),
                     reinterpret_cast<PVOID>(replacement)) != NO_ERROR) {
        DetourTransactionAbort();
        original = nullptr;
        return false;
    }
    if (DetourTransactionCommit() != NO_ERROR) {
        original = nullptr;
        return false;
    }
    return true;
}

template <typename Function>
bool attachNativeLifecycleHook(Function &original, Function replacement) {
    // Before QApplication exists there is only startup work to coordinate.
    // Once Houdini is running, every process thread must participate in the
    // Detours transaction or installation becomes timing-dependent.
    return QCoreApplication::instance()
        ? attachInlineHook(original, replacement)
        : attachStartupHook(original, replacement);
}

// The r(...) field in Houdini's .ui resources is returned by
// UI_HelpFeel::getHelpText as a temporary UT_StringHolder. Translate that
// return value only; the cached help field on the source gadget is unchanged.
// MSVC x64 passes the hidden return buffer in RDX and UI_DeviceEvent in R8.
using UIHelpFeelGetTextFn = UT_StringHolder *(*)(
    void *, UT_StringHolder *, UI_DeviceEvent *);
UIHelpFeelGetTextFn g_uiHelpFeelGetText = nullptr;
bool g_uiHelpFeelGetTextHookInstalled = false;

UT_StringHolder *hookedUIHelpFeelGetText(void *self, UT_StringHolder *result,
                                         UI_DeviceEvent *event) {
    if (!g_uiHelpFeelGetText || !result)
        return result;
    UT_StringHolder *returned = g_uiHelpFeelGetText(self, result, event);
    UT_StringHolder *value = returned ? returned : result;
    const QString source = QString::fromUtf8(value->c_str());
    const QString translated = displayTranslation(source);
    if (!translated.isEmpty()) {
        const QByteArray utf8 = translated.toUtf8();
        *value = UT_StringHolder(utf8.constData(), utf8.size());
    }
    return returned ? returned : result;
}

bool installUIHelpFeelGetTextHook() {
    if (g_uiHelpFeelGetTextHookInstalled)
        return true;
    HMODULE ui = GetModuleHandleW(L"libUI.dll");
    if (!ui)
        return false;
    g_uiHelpFeelGetText = reinterpret_cast<UIHelpFeelGetTextFn>(GetProcAddress(
        ui, "?getHelpText@UI_HelpFeel@@UEAA?AVUT_StringHolder@@"
            "AEAVUI_DeviceEvent@@@Z"));
    if (!g_uiHelpFeelGetText)
        return false;
    g_uiHelpFeelGetTextHookInstalled = attachNativeLifecycleHook(
        g_uiHelpFeelGetText, &hookedUIHelpFeelGetText);
    hookLog("UIHelpFeelGetTextHook: installed=%d",
            g_uiHelpFeelGetTextHookInstalled ? 1 : 0);
    return g_uiHelpFeelGetTextHookInstalled;
}

// ---------------------------------------------------------------------------
// Houdini native main-menu actions. MainMenuCommon.xml can only create
// UI_MenuBarItem submenus. For our two sentinel entries, intercept the private
// UI item lifecycle so they behave as direct actions and never open a submenu.
// ---------------------------------------------------------------------------
using UIMenuBarItemCtorFn = void *(*)(void *, const char *, void *);
using UIMenuBarItemSelectFn = void (*)(void *, void *);

UIMenuBarItemCtorFn g_uiMenuBarItemMenuCtor = nullptr;
UIMenuBarItemCtorFn g_uiMenuBarItemListCtor = nullptr;
UIMenuBarItemSelectFn g_uiMenuBarItemBeginSelect = nullptr;
UIMenuBarItemSelectFn g_uiMenuBarItemEndSelect = nullptr;
UIMenuBarItemSelectFn g_uiMenuBarItemBeginLocate = nullptr;
UIMenuBarItemSelectFn g_uiMenuBarItemEndLocate = nullptr;
std::atomic<void *> g_languageMenuBarItem{nullptr};
std::atomic<void *> g_authorMenuBarItem{nullptr};
std::atomic_bool g_nativeMenuHooksInstalled{false};
std::atomic_bool g_languageRefreshScheduled{false};
std::atomic_bool g_languageMenuHovered{false};
std::atomic_bool g_authorMenuHovered{false};
HCURSOR g_authorPreviousCursor = nullptr;
bool g_menuCtorHookInstalled = false;
bool g_listCtorHookInstalled = false;
bool g_beginSelectHookInstalled = false;
bool g_endSelectHookInstalled = false;
bool g_beginLocateHookInstalled = false;
bool g_endLocateHookInstalled = false;

void rememberNativeMenuItem(void *self, const char *label) {
    if (!self || !label)
        return;
    if (strcmp(label, "HoudiniChineseLanguageMenu") == 0)
        g_languageMenuBarItem.store(self, std::memory_order_release);
    else if (strcmp(label, "HoudiniChineseAuthorLink") == 0)
        g_authorMenuBarItem.store(self, std::memory_order_release);
}

void *hookedUIMenuBarItemMenuCtor(void *self, const char *label, void *menu) {
    void *result = g_uiMenuBarItemMenuCtor(self, label, menu);
    rememberNativeMenuItem(self, label);
    return result;
}

void *hookedUIMenuBarItemListCtor(void *self, const char *label, void *list) {
    void *result = g_uiMenuBarItemListCtor(self, label, list);
    rememberNativeMenuItem(self, label);
    return result;
}

void scheduleLanguageRefresh() {
    if (auto *app = QCoreApplication::instance()) {
        if (!g_languageRefreshScheduled.exchange(
                true, std::memory_order_acq_rel)) {
            QTimer::singleShot(0, app, [] {
                g_languageRefreshScheduled.store(
                    false, std::memory_order_release);
                refreshLanguageDisplay();
            });
        }
    } else {
        forceMainWindowRepaint();
    }
}

// A visible Houdini gadget help tip owns a rendered copy of getHelpText()'s
// result. Repainting cannot change that copy. Re-enter libUI's own help-tip
// lifecycle with its saved locate event so the active tip is rebuilt through
// getHelpText() immediately, without synthesizing mouse input.
void rebuildActiveHoudiniHelpTip() {
    using RemoveActiveHelpFn = void (*)(void *);
    using DisplayHelpMsgFn = void (*)(void *, void *);
    static void **currentHelper = nullptr;
    static void *locateEvent = nullptr;
    static RemoveActiveHelpFn removeActiveHelp = nullptr;
    static DisplayHelpMsgFn displayHelpMsg = nullptr;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        if (HMODULE ui = GetModuleHandleW(L"libUI.dll")) {
            currentHelper = reinterpret_cast<void **>(GetProcAddress(
                ui, "?ourCurrentHelper@UI_HelpFeel@@0PEAV1@EA"));
            locateEvent = GetProcAddress(
                ui, "?ourLocateEvent@UI_HelpFeel@@0VUI_DeviceEvent@@A");
            removeActiveHelp = reinterpret_cast<RemoveActiveHelpFn>(
                GetProcAddress(
                    ui, "?removeActiveHelp@UI_HelpFeel@@SAXPEAVUI_Feel@@@Z"));
            displayHelpMsg = reinterpret_cast<DisplayHelpMsgFn>(GetProcAddress(
                ui, "?displayHelpMsg@UI_HelpFeel@@IEAAXPEAVUI_Event@@@Z"));
        }
    }
    if (!currentHelper || !*currentHelper || !locateEvent ||
        !removeActiveHelp || !displayHelpMsg) {
        return;
    }

    void *helper = *currentHelper;
    removeActiveHelp(nullptr);
    displayHelpMsg(helper, locateEvent);
}

void toggleLanguage() {
    const bool enabled = !g_enabled.load(std::memory_order_acquire);
    g_enabled.store(enabled, std::memory_order_release);
    rebuildActiveHoudiniHelpTip();
    scheduleLanguageRefresh();
}

void openHotkeyDialog() {
    if (g_hotkeyDialog && g_hotkeyDialog->isVisible()) {
        g_hotkeyDialog->raise();
        g_hotkeyDialog->activateWindow();
        return;
    }
    auto *dialog = new HoudiniChineseHotkeyDialog(
        QApplication::activeWindow(), g_toggleKey, g_hotkeyDialogOpen,
        g_hotkeyConfigPath);
    g_hotkeyDialog = dialog;
    QObject::connect(dialog, &QObject::destroyed, [] {
        g_hotkeyDialog = nullptr;
        g_hotkeyDialogOpen = false;
    });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

bool isRightButtonEvent(const void *rawEvent) {
    const auto *event = static_cast<const UI_Event *>(rawEvent);
    return event &&
        (event->state.values[DEVICE_DIM_W] & UI_RIGHT_BUTTON) != 0;
}

bool handleNativeMenuAction(void *self, void *event) {
    if (self == g_languageMenuBarItem.load(std::memory_order_acquire)) {
        // Do not broadcast Houdini UI events while libUI is still dispatching
        // beginSelect(). Run both actions after the native event unwinds.
        if (auto *app = QCoreApplication::instance()) {
            if (isRightButtonEvent(event))
                QTimer::singleShot(0, app, [] { openHotkeyDialog(); });
            else
                QTimer::singleShot(0, app, [] { toggleLanguage(); });
        }
        return true;
    }
    if (self == g_authorMenuBarItem.load(std::memory_order_acquire)) {
        if (!isRightButtonEvent(event)) {
            QDesktopServices::openUrl(QUrl(QStringLiteral(
                "https://space.bilibili.com/281243426?spm_id_from=333.1007.0.0")));
        }
        return true;
    }
    return false;
}

void hookedUIMenuBarItemBeginSelect(void *self, void *event) {
    if (!handleNativeMenuAction(self, event))
        g_uiMenuBarItemBeginSelect(self, event);
}

void hookedUIMenuBarItemEndSelect(void *self, void *event) {
    if (self == g_languageMenuBarItem.load(std::memory_order_acquire) ||
        self == g_authorMenuBarItem.load(std::memory_order_acquire))
        return;
    g_uiMenuBarItemEndSelect(self, event);
}

void hookedUIMenuBarItemBeginLocate(void *self, void *event) {
    g_uiMenuBarItemBeginLocate(self, event);
    if (self == g_languageMenuBarItem.load(std::memory_order_acquire)) {
        g_languageMenuHovered.store(true, std::memory_order_release);
        g_authorMenuHovered.store(false, std::memory_order_release);
    }
    if (self == g_authorMenuBarItem.load(std::memory_order_acquire)) {
        g_authorMenuHovered.store(true, std::memory_order_release);
        g_languageMenuHovered.store(false, std::memory_order_release);
        g_authorPreviousCursor = SetCursor(
            LoadCursorW(nullptr, MAKEINTRESOURCEW(32649)));
    }
}

void hookedUIMenuBarItemEndLocate(void *self, void *event) {
    g_uiMenuBarItemEndLocate(self, event);
    if (self == g_languageMenuBarItem.load(std::memory_order_acquire))
        g_languageMenuHovered.store(false, std::memory_order_release);
    if (self == g_authorMenuBarItem.load(std::memory_order_acquire)) {
        g_authorMenuHovered.store(false, std::memory_order_release);
        if (g_authorPreviousCursor)
            SetCursor(g_authorPreviousCursor);
        g_authorPreviousCursor = nullptr;
    }
}

class NativeMenuEventFilter final : public QAbstractNativeEventFilter {
public:
    bool nativeEventFilter(const QByteArray &, void *message,
                           qintptr *result) override {
        const auto *nativeMessage = static_cast<const MSG *>(message);
        if (!nativeMessage)
            return false;
        if (nativeMessage->message == WM_SETCURSOR &&
            g_authorMenuHovered.load(std::memory_order_acquire)) {
            SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32649)));
            if (result)
                *result = TRUE;
            return true;
        }
        if (nativeMessage->message == WM_RBUTTONDOWN &&
            g_languageMenuHovered.load(std::memory_order_acquire)) {
            if (auto *app = QCoreApplication::instance())
                QTimer::singleShot(0, app, [] { openHotkeyDialog(); });
            if (result)
                *result = 0;
            return true;
        }
        return false;
    }
};

void installNativeMenuEventFilter() {
    static NativeMenuEventFilter filter;
    static bool installed = false;
    if (!installed && QCoreApplication::instance()) {
        QCoreApplication::instance()->installNativeEventFilter(&filter);
        installed = true;
    }
}

bool installNativeMenuActionHooks() {
    if (g_nativeMenuHooksInstalled.load())
        return true;
    HMODULE ui = GetModuleHandleW(L"libUI.dll");
    if (!ui)
        return false;

    if (!g_menuCtorHookInstalled) {
        g_uiMenuBarItemMenuCtor = reinterpret_cast<UIMenuBarItemCtorFn>(
            GetProcAddress(ui, "??0UI_MenuBarItem@@QEAA@PEBDPEAVUI_Menu@@@Z"));
        g_menuCtorHookInstalled = attachNativeLifecycleHook(
            g_uiMenuBarItemMenuCtor, &hookedUIMenuBarItemMenuCtor);
    }
    if (!g_listCtorHookInstalled) {
        g_uiMenuBarItemListCtor = reinterpret_cast<UIMenuBarItemCtorFn>(
            GetProcAddress(ui, "??0UI_MenuBarItem@@QEAA@PEBDPEAVUI_ItemList@@@Z"));
        g_listCtorHookInstalled = attachNativeLifecycleHook(
            g_uiMenuBarItemListCtor, &hookedUIMenuBarItemListCtor);
    }
    if (!g_beginSelectHookInstalled) {
        g_uiMenuBarItemBeginSelect = reinterpret_cast<UIMenuBarItemSelectFn>(
            GetProcAddress(ui, "?beginSelect@UI_MenuBarItem@@UEAAXPEAVUI_Event@@@Z"));
        g_beginSelectHookInstalled = attachNativeLifecycleHook(
            g_uiMenuBarItemBeginSelect, &hookedUIMenuBarItemBeginSelect);
    }
    if (!g_endSelectHookInstalled) {
        g_uiMenuBarItemEndSelect = reinterpret_cast<UIMenuBarItemSelectFn>(
            GetProcAddress(ui, "?endSelect@UI_MenuBarItem@@UEAAXPEAVUI_Event@@@Z"));
        g_endSelectHookInstalled = attachNativeLifecycleHook(
            g_uiMenuBarItemEndSelect, &hookedUIMenuBarItemEndSelect);
    }
    if (!g_beginLocateHookInstalled) {
        g_uiMenuBarItemBeginLocate = reinterpret_cast<UIMenuBarItemSelectFn>(
            GetProcAddress(ui, "?beginLocate@UI_MenuBarItem@@UEAAXPEAVUI_Event@@@Z"));
        g_beginLocateHookInstalled = attachNativeLifecycleHook(
            g_uiMenuBarItemBeginLocate, &hookedUIMenuBarItemBeginLocate);
    }
    if (!g_endLocateHookInstalled) {
        g_uiMenuBarItemEndLocate = reinterpret_cast<UIMenuBarItemSelectFn>(
            GetProcAddress(ui, "?endLocate@UI_MenuBarItem@@UEAAXPEAVUI_Event@@@Z"));
        g_endLocateHookInstalled = attachNativeLifecycleHook(
            g_uiMenuBarItemEndLocate, &hookedUIMenuBarItemEndLocate);
    }
    const bool installed =
        (g_menuCtorHookInstalled || g_listCtorHookInstalled) &&
        g_beginSelectHookInstalled && g_endSelectHookInstalled &&
        g_beginLocateHookInstalled && g_endLocateHookInstalled;
    g_nativeMenuHooksInstalled.store(installed);
    hookLog("NativeMenuHooks: menuCtor=%d listCtor=%d begin=%d end=%d",
            g_menuCtorHookInstalled ? 1 : 0,
            g_listCtorHookInstalled ? 1 : 0,
            g_beginSelectHookInstalled ? 1 : 0,
            g_endSelectHookInstalled ? 1 : 0);
    return installed;
}

using QSGInlineAddTextLayoutFn = void (__fastcall *)(
    void *, QPointF, QTextLayout *, int, int, int, int);
QSGInlineAddTextLayoutFn g_qsgInlineAddTextLayout = nullptr;

std::unique_ptr<QTextLayout> makeQuickDisplayLayout(
    const QTextLayout *source, const QString &text) {
    if (!source || text.isEmpty())
        return {};

    auto result = std::make_unique<QTextLayout>(text, source->font());
    result->setTextOption(source->textOption());
    result->setCacheEnabled(source->cacheEnabled());

    const QList<QTextLayout::FormatRange> formats = source->formats();
    if (formats.size() == 1) {
        QTextLayout::FormatRange format = formats.constFirst();
        format.start = 0;
        format.length = text.size();
        result->setFormats({format});
    }

    result->beginLayout();
    const int sourceLineCount = (std::max)(1, source->lineCount());
    for (int index = 0; index < sourceLineCount; ++index) {
        QTextLine line = result->createLine();
        if (!line.isValid())
            break;
        if (source->lineCount() <= 0)
            continue;
        const QTextLine original = source->lineAt(
            (std::min)(index, source->lineCount() - 1));
        const qreal sourceWidth = original.width() > 0.0
            ? original.width()
            : (std::max)(qreal{1.0}, original.naturalTextWidth());
        const bool contentSized =
            sourceWidth <= original.naturalTextWidth() + 1.0;
        if (contentSized)
            line.setLineWidth(1000000.0);
        const qreal width = contentSized
            ? (std::max)(qreal{1.0}, line.naturalTextWidth())
            : sourceWidth;
        line.setLineWidth(width);
        line.setPosition(original.position());
    }
    result->endLayout();

    if (result->lineCount() == 0)
        return {};
    const QTextLine last = result->lineAt(result->lineCount() - 1);
    if (last.textStart() + last.textLength() < text.size())
        return {};
    return result;
}

void __fastcall hookedQSGInlineAddTextLayout(
    void *node, QPointF position, QTextLayout *layout,
    int selectionStart, int selectionCount, int lineStart, int lineCount) {
    if (!g_qsgInlineAddTextLayout)
        return;

    const bool wholeLayout = layout && lineStart == 0 &&
        (lineCount == -1 || lineCount == layout->lineCount());
    const bool selected = selectionStart != -1 || selectionCount != -1;
    const QList<QTextLayout::FormatRange> formats = layout
        ? layout->formats() : QList<QTextLayout::FormatRange>{};
    const bool unsafeFormats = formats.size() > 1 ||
        (formats.size() == 1 &&
         (formats.constFirst().start != 0 ||
          formats.constFirst().length < layout->text().size()));
    const bool preedit = layout && !layout->preeditAreaText().isEmpty();

    if (layout && wholeLayout && !selected && !unsafeFormats && !preedit) {
        const QString translated = displayTranslation(layout->text());
        if (!translated.isEmpty()) {
            auto display = makeQuickDisplayLayout(layout, translated);
            if (display) {
                g_qsgInlineAddTextLayout(
                    node, position, display.get(), selectionStart,
                    selectionCount, lineStart,
                    lineCount == -1 ? -1 : display->lineCount());
                return;
            }
        }
    }

    g_qsgInlineAddTextLayout(node, position, layout, selectionStart,
                             selectionCount, lineStart, lineCount);
}

bool installQtQuickTextLayoutHook() {
    if (g_qsgInlineAddTextLayout)
        return true;
    HMODULE quick = GetModuleHandleW(L"Qt6Quick.dll");
    if (!quick)
        return false;
    constexpr const char *symbol =
        "?doAddTextLayout@QSGInternalTextNode@@MEAAXVQPointF@@"
        "PEAVQTextLayout@@HHHH@Z";
    g_qsgInlineAddTextLayout = reinterpret_cast<QSGInlineAddTextLayoutFn>(
        GetProcAddress(quick, symbol));
    const bool installed = attachInlineHook(
        g_qsgInlineAddTextLayout, hookedQSGInlineAddTextLayout);
    hookLog("installQtQuickTextLayoutHook: target=%p installed=%d",
            reinterpret_cast<void *>(g_qsgInlineAddTextLayout),
            installed ? 1 : 0);
    return installed;
}

using QTextLayoutSetTextFn = void (__fastcall *)(QTextLayout *,
                                                 const QString &);
QTextLayoutSetTextFn g_qtextLayoutSetText = nullptr;
uintptr_t g_quickUpdateLayoutBegin = 0;
uintptr_t g_quickUpdateLayoutEnd = 0;

bool isQuickTextUpdateLayoutCall() {
    if (!g_quickUpdateLayoutBegin || !g_quickUpdateLayoutEnd)
        return false;
    void *frames[16] = {};
    const USHORT count = CaptureStackBackTrace(1, 16, frames, nullptr);
    for (USHORT index = 0; index < count; ++index) {
        const uintptr_t address = reinterpret_cast<uintptr_t>(frames[index]);
        if (address >= g_quickUpdateLayoutBegin &&
            address < g_quickUpdateLayoutEnd)
            return true;
    }
    return false;
}

void __fastcall hookedQTextLayoutSetText(QTextLayout *self,
                                         const QString &source) {
    if (!g_qtextLayoutSetText)
        return;
    if (!isQuickTextUpdateLayoutCall() ||
        (source.contains(QLatin1Char('<')) &&
         source.contains(QLatin1Char('>')))) {
        g_qtextLayoutSetText(self, source);
        return;
    }

    const QString translated = displayTranslation(source);
    if (translated.isEmpty()) {
        g_qtextLayoutSetText(self, source);
        return;
    }

    g_qtextLayoutSetText(self, translated);
}

bool installQtQuickLayoutInputHook() {
    if (g_qtextLayoutSetText)
        return true;
    HMODULE gui = GetModuleHandleW(L"Qt6Gui.dll");
    HMODULE quick = GetModuleHandleW(L"Qt6Quick.dll");
    if (!gui || !quick)
        return false;

    g_qtextLayoutSetText = reinterpret_cast<QTextLayoutSetTextFn>(
        GetProcAddress(gui, "?setText@QTextLayout@@QEAAXAEBVQString@@@Z"));
    g_quickUpdateLayoutBegin = reinterpret_cast<uintptr_t>(GetProcAddress(
        quick, "?updateLayout@QQuickTextPrivate@@QEAAXXZ"));
    g_quickUpdateLayoutEnd = reinterpret_cast<uintptr_t>(GetProcAddress(
        quick, "?updatePaintNode@QQuickText@@MEAAPEAVQSGNode@@PEAV2@"
               "PEAUUpdatePaintNodeData@QQuickItem@@@Z"));
    if (!g_qtextLayoutSetText || !g_quickUpdateLayoutBegin ||
        g_quickUpdateLayoutEnd <= g_quickUpdateLayoutBegin) {
        g_qtextLayoutSetText = nullptr;
        hookLog("installQtQuickLayoutInputHook: required symbols missing");
        return false;
    }

    const bool installed = attachInlineHook(g_qtextLayoutSetText,
                                              hookedQTextLayoutSetText);
    hookLog("installQtQuickLayoutInputHook: installed=%d",
            installed ? 1 : 0);
    return installed;
}

using UITextPaintFn = void (*)(void *, QStylePainter *, const QRect &, void *);
UITextPaintFn g_uiTextPaint = nullptr;
UITextPaintFn g_uiTableTextPaint = nullptr;
UITextPaintFn g_uiTableIconTextPaint = nullptr;

void paintTranslatedUIText(void *self, QStylePainter *painter,
                           const QRect &rect, void *data,
                           UITextPaintFn originalPaint) {
    if (!originalPaint || !self) {
        if (originalPaint)
            originalPaint(self, painter, rect, data);
        return;
    }
    struct ScopedUiTextPaint final {
        bool previous;
        ScopedUiTextPaint() : previous(g_allowHoudiniUiText) {
            g_allowHoudiniUiText = true;
        }
        ~ScopedUiTextPaint() { g_allowHoudiniUiText = previous; }
    } guard;
    originalPaint(self, painter, rect, data);
}

void hookedUITextPaint(void *self, QStylePainter *painter,
                       const QRect &rect, void *data) {
    paintTranslatedUIText(self, painter, rect, data, g_uiTextPaint);
}

void hookedUITableTextPaint(void *self, QStylePainter *painter,
                            const QRect &rect, void *data) {
    paintTranslatedUIText(self, painter, rect, data, g_uiTableTextPaint);
}

void hookedUITableIconTextPaint(void *self, QStylePainter *painter,
                                const QRect &rect, void *data) {
    paintTranslatedUIText(self, painter, rect, data, g_uiTableIconTextPaint);
}

bool patchUITextPaintVtable(HMODULE ui, const char *vtableSymbol,
                           const char *paintSymbol, void *hook,
                           UITextPaintFn &original) {
    void **vtable = reinterpret_cast<void **>(GetProcAddress(ui, vtableSymbol));
    void *paint = reinterpret_cast<void *>(GetProcAddress(ui, paintSymbol));
    if (!vtable || !paint)
        return false;

    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(vtable, &mbi, sizeof(mbi)) != sizeof(mbi))
        return false;
    const auto end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) +
                     static_cast<uintptr_t>(mbi.RegionSize);
    const auto start = reinterpret_cast<uintptr_t>(vtable);
    const size_t available = end > start
        ? static_cast<size_t>((end - start) / sizeof(void *)) : 0;
    const size_t limit = (std::min)(available, size_t{256});
    for (size_t i = 0; i < limit; ++i) {
        if (vtable[i] == hook)
            return true;
        if (vtable[i] != paint)
            continue;

        original = reinterpret_cast<UITextPaintFn>(paint);
        DWORD oldProtection = 0;
        if (!VirtualProtect(&vtable[i], sizeof(void *), PAGE_READWRITE,
                            &oldProtection))
            return false;
        vtable[i] = hook;
        DWORD ignored = 0;
        VirtualProtect(&vtable[i], sizeof(void *), oldProtection, &ignored);
        FlushInstructionCache(GetCurrentProcess(), &vtable[i], sizeof(void *));
        g_hookSlots.push_back({&vtable[i], paint, hook});
        return true;
    }
    return false;
}

bool installUITextPaintHook() {
    HMODULE ui = GetModuleHandleW(L"libUI.dll");
    if (!ui)
        return false;
    void **vtable = reinterpret_cast<void **>(GetProcAddress(ui,
        "??_7UI_Text@@6B@"));
    void *paint = reinterpret_cast<void *>(GetProcAddress(ui,
        "?paint@UI_Text@@UEAAXAEAVQStylePainter@@AEBVQRect@@PEAX@Z"));
    if (!vtable || !paint) {
        hookLog("UITextPaintHook: missing vtable=%p paint=%p",
                vtable, paint);
        return false;
    }
    g_uiTextPaint = reinterpret_cast<UITextPaintFn>(paint);

    // SI_Tree calls UI_Text::paint directly through libSI.dll's import table,
    // not through UI_Text's vtable. Patch those direct callers as well; the
    // callback and temporary text substitution remain exactly the same.
    for (HMODULE mod : loadedModules()) {
        if (mod == g_moduleHandle)
            continue;
        replaceImportInModule(mod, g_hookSlots, paint,
                              reinterpret_cast<void *>(&hookedUITextPaint));
    }

    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(vtable, &mbi, sizeof(mbi)) != sizeof(mbi))
        return false;
    const auto end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) +
                     static_cast<uintptr_t>(mbi.RegionSize);
    const auto start = reinterpret_cast<uintptr_t>(vtable);
    const size_t available = end > start
        ? static_cast<size_t>((end - start) / sizeof(void *)) : 0;
    const size_t limit = (std::min)(available, size_t{256});
    for (size_t i = 0; i < limit; ++i) {
        if (vtable[i] == reinterpret_cast<void *>(&hookedUITextPaint))
            return true;
        if (vtable[i] != paint)
            continue;

        DWORD oldProtection = 0;
        if (!VirtualProtect(&vtable[i], sizeof(void *), PAGE_READWRITE,
                            &oldProtection))
            return false;
        vtable[i] = reinterpret_cast<void *>(&hookedUITextPaint);
        DWORD ignored = 0;
        VirtualProtect(&vtable[i], sizeof(void *), oldProtection, &ignored);
        FlushInstructionCache(GetCurrentProcess(), &vtable[i], sizeof(void *));
        g_hookSlots.push_back({&vtable[i], paint,
                               reinterpret_cast<void *>(&hookedUITextPaint)});
        hookLog("UITextPaintHook: vtable patched slot=%zu", i);
        return true;
    }
    hookLog("UITextPaintHook: paint slot not found");
    return false;
}

void installUITableTextPaintHooks() {
    HMODULE ui = GetModuleHandleW(L"libUI.dll");
    if (!ui)
        return;
    patchUITextPaintVtable(ui,
        "??_7?$UI_TableListEntryBase@VUI_Text@@@@6BUI_Text@@@",
        "?paint@?$UI_TableListEntryBase@VUI_Text@@@@UEAAXAEAVQStylePainter@@AEBVQRect@@PEAX@Z",
        reinterpret_cast<void *>(&hookedUITableTextPaint),
        g_uiTableTextPaint);
    patchUITextPaintVtable(ui,
        "??_7?$UI_TableListEntryBase@VUI_IconText@@@@6BUI_IconText@@@",
        "?paint@?$UI_TableListEntryBase@VUI_IconText@@@@UEAAXAEAVQStylePainter@@AEBVQRect@@PEAX@Z",
        reinterpret_cast<void *>(&hookedUITableIconTextPaint),
        g_uiTableIconTextPaint);
}

void patchDrawTextModules() {
    if (!g_hooksInstalled)
        return;
    const size_t before = g_hookSlots.size();
    struct Sym { void *orig; void *hook; };
    Sym syms[] = {
        {(void *)g_drawPoint,     (void *)&hookedDrawPoint},
        {(void *)g_drawPointF,    (void *)&hookedDrawPointF},
        {(void *)g_drawPointF2,   (void *)&hookedDrawPointF2},
        {(void *)g_drawRect,      (void *)&hookedDrawRect},
        {(void *)g_drawRectFOption,(void *)&hookedDrawRectFOption},
        {(void *)g_drawRectFAlign,(void *)&hookedDrawRectFAlign},
        {(void *)g_drawXY,        (void *)&hookedDrawXY},
        {(void *)g_drawXYWH,      (void *)&hookedDrawXYWH},
    };
    for (HMODULE mod : loadedModules()) {
        if (mod == g_moduleHandle)
            continue;
        for (const Sym &s : syms) {
            if (s.orig)
                replaceImportInModule(mod, g_hookSlots, s.orig, s.hook);
        }
    }
    if (g_hookSlots.size() != before)
        hookLog("patchDrawTextModules: slots grew %zu -> %zu",
                before, g_hookSlots.size());
}

// Patch QGraphics text paint imports. The bounded rescan catches node editor
// modules that Houdini loads only after a project opens.
bool installNodeTextHooks() {
    HMODULE qtWidgets = GetModuleHandleW(L"Qt6Widgets.dll");
    if (!qtWidgets)
        return false;
    void *origSimple = reinterpret_cast<void *>(GetProcAddress(qtWidgets,
        "?paint@QGraphicsSimpleTextItem@@UEAAXPEAVQPainter@@PEBVQStyleOptionGraphicsItem@@PEAVQWidget@@@Z"));
    if (origSimple) {
        g_graphicsSimpleTextPaint = reinterpret_cast<GraphicsSimpleTextPaint>(origSimple);
        for (HMODULE mod : loadedModules()) {
            if (mod == g_moduleHandle)
                continue;
            replaceImportInModule(
                mod, g_hookSlots, origSimple,
                reinterpret_cast<void *>(&hookedGraphicsSimpleTextPaint));
        }
    }
    void *origText = reinterpret_cast<void *>(GetProcAddress(qtWidgets,
        "?paint@QGraphicsTextItem@@UEAAXPEAVQPainter@@PEBVQStyleOptionGraphicsItem@@PEAVQWidget@@@Z"));
    if (origText) {
        g_graphicsTextPaint = reinterpret_cast<GraphicsTextPaint>(origText);
        for (HMODULE mod : loadedModules()) {
            if (mod == g_moduleHandle)
                continue;
            replaceImportInModule(
                mod, g_hookSlots, origText,
                reinterpret_cast<void *>(&hookedGraphicsTextPaint));
        }
    }
    return true;
}

// Hook QPainter::drawStaticText for network editor titles and names.
void installStaticTextHooks() {
    HMODULE qtGui = GetModuleHandleW(L"Qt6Gui.dll");
    if (!qtGui)
        return;
    if (!g_drawStaticTextPF) {
        g_drawStaticTextPF = reinterpret_cast<DrawStaticTextPF>(GetProcAddress(
            qtGui,
            "?drawStaticText@QPainter@@QEAAXAEBVQPointF@@AEBVQStaticText@@@Z"));
    }
    if (!g_drawStaticTextPF)
        return;
    for (HMODULE mod : loadedModules()) {
        if (mod != g_moduleHandle)
            replaceImportInModule(
                mod, g_hookSlots, reinterpret_cast<void *>(g_drawStaticTextPF),
                reinterpret_cast<void *>(&hookedDrawStaticText));
    }
}

// Resolve Qt 6 font-metric symbols and patch their import slots.
// ---------------------------------------------------------------------------
// 节点文字（真正入口）：网络编辑器文字经 RV_TextRender::addText / renderText
// （libRV.dll 定义，libDM.dll 导入），接收 const char* 文本。在文本压进字体
// 几何前替换成中文。本质与八猴 Font::CompiledString 同类 —— 节点文字的 hook 点。
// ---------------------------------------------------------------------------
std::string translateTextToUtf8(const char *text) {
    if (!text || !*text)
        return {};
    const QString q = QString::fromUtf8(text);
    const QString t = displayTranslation(q);
    return t.isEmpty() ? std::string() : std::string(t.toUtf8());
}

using RVAddTextFn = void (*)(void *, const char *, void *, float, float, float,
                             void *, float);
using RVAddText2Fn = void (*)(void *, const char *, void *, float, float,
                              void *, float);
using RVRenderFn  = void (*)(void *, void *, const char *, float, float, float,
                             void *, float, void *);
RVAddTextFn g_rvAddText = nullptr;
RVAddText2Fn g_rvAddText2 = nullptr;
RVRenderFn  g_rvRender   = nullptr;

void hookedRVAddText(void *self, const char *text, void *font, float a, float b,
                     float c, void *color, float d) {
    if (!g_rvAddText)
        return;
    const std::string tr = translateTextToUtf8(text);
    g_rvAddText(self, tr.empty() ? text : tr.c_str(), font, a, b, c, color, d);
}
void hookedRVAddText2(void *self, const char *text, void *font, float a, float b,
                      void *color, float d) {
    if (!g_rvAddText2)
        return;
    const std::string tr = translateTextToUtf8(text);
    g_rvAddText2(self, tr.empty() ? text : tr.c_str(), font, a, b, color, d);
}
void hookedRVRender(void *render, void *font, const char *text, float a, float b,
                    float c, void *color, float d, void *rect) {
    if (!g_rvRender)
        return;
    const std::string tr = translateTextToUtf8(text);
    g_rvRender(render, font, tr.empty() ? text : tr.c_str(), a, b, c, color, d, rect);
}

void installNodeRenderTextHooks() {
    HMODULE rv = GetModuleHandleW(L"libRV.dll");
    if (!rv) {
        hookLog("installNodeRenderTextHooks: libRV.dll not loaded");
        return;
    }
    void *add = reinterpret_cast<void *>(GetProcAddress(rv,
        "?addText@RV_TextRender@@QEAAXPEBDAEAVRE_Font@@MMMAEBVUT_Color@@M@Z"));
    if (add) {
        g_rvAddText = reinterpret_cast<RVAddTextFn>(add);
        if (replaceImportAllModules(g_hookSlots, add,
                                    reinterpret_cast<void *>(&hookedRVAddText)))
            hookLog("installNodeRenderTextHooks: addText IAT patched");
    }
    void *add2 = reinterpret_cast<void *>(GetProcAddress(rv,
        "?addText@RV_TextRender@@QEAAXPEBDAEAVRE_Font@@MMAEBVUT_Color@@M@Z"));
    if (add2) {
        g_rvAddText2 = reinterpret_cast<RVAddText2Fn>(add2);
        if (replaceImportAllModules(g_hookSlots, add2,
                                    reinterpret_cast<void *>(&hookedRVAddText2)))
            hookLog("installNodeRenderTextHooks: addText2 IAT patched");
    }
    void *rnd = reinterpret_cast<void *>(GetProcAddress(rv,
        "?renderText@RV_TextRender@@SAXPEAVRV_Render@@AEAVRE_Font@@PEBDMMMAEBVUT_Color@@MAEBV?$UT_Rect@VUT_DimRectImpl@@@@@Z"));
    if (rnd) {
        g_rvRender = reinterpret_cast<RVRenderFn>(rnd);
        if (replaceImportAllModules(g_hookSlots, rnd,
                                    reinterpret_cast<void *>(&hookedRVRender)))
            hookLog("installNodeRenderTextHooks: renderText IAT patched");
    }
    hookLog("installNodeRenderTextHooks: addText=%p addText2=%p render=%p",
            (void *)g_rvAddText, (void *)g_rvAddText2, (void *)g_rvRender);
}

std::vector<ImportHookSlot> g_fontHookSlots;

bool isExecutableCodeAddr(const void *p) {
    if (!p) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT || mbi.Protect == PAGE_NOACCESS) return false;
    const DWORD exec = PAGE_EXECUTE | PAGE_EXECUTE_READ |
                       PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return (mbi.Protect & exec) != 0;
}

bool fontSymbolsAreValid() {
    const void *ptrs[] = {
        (void *)g_fmHAdv, (void *)g_fmBRect, (void *)g_fmBRectRect,
        (void *)g_fmBRectXYWH, (void *)g_fmSize, (void *)g_fmTBRect,
        (void *)g_fmElide, (void *)g_fmfHAdv, (void *)g_fmfBRect,
        (void *)g_fmfBRectRect, (void *)g_fmfSize, (void *)g_fmfTBRect,
        (void *)g_fmfElide,
    };
    bool found = false;
    for (const void *p : ptrs) {
        if (!p)
            continue;
        found = true;
        if (!isExecutableCodeAddr(p))
            return false;
    }
    return found && g_fmHAdv != nullptr;
}

void patchFontModules() {
    if (!g_fontMeasureReady)
        return;
    struct Sym { void *orig; void *hook; };
    Sym syms[] = {
        {(void *)g_fmHAdv, (void *)&hookedFontHAdv},
        {(void *)g_fmBRect, (void *)&hookedFontBRect},
        {(void *)g_fmBRectRect, (void *)&hookedFontBRectRect},
        {(void *)g_fmBRectXYWH, (void *)&hookedFontBRectXYWH},
        {(void *)g_fmSize, (void *)&hookedFontSize},
        {(void *)g_fmTBRect, (void *)&hookedFontTBRect},
        {(void *)g_fmElide, (void *)&hookedFontElide},
        {(void *)g_fmfHAdv, (void *)&hookedFontFHAdv},
        {(void *)g_fmfBRect, (void *)&hookedFontFBRect},
        {(void *)g_fmfBRectRect, (void *)&hookedFontFBRectRect},
        {(void *)g_fmfSize, (void *)&hookedFontFSize},
        {(void *)g_fmfTBRect, (void *)&hookedFontFTBRect},
        {(void *)g_fmfElide, (void *)&hookedFontFElide},
    };
    for (const Sym &s : syms) {
        if (s.orig)
            replaceImportAllModules(g_fontHookSlots, s.orig, s.hook);
    }
}

void installFontMeasurementHooks() {
    if (g_fontHooksInstalled)
        return;
    HMODULE qtGui = GetModuleHandleW(L"Qt6Gui.dll");
    if (!qtGui)
        return;
    g_fmHAdv = (FmHAdv)GetProcAddress(qtGui,
        "?horizontalAdvance@QFontMetrics@@QEBAHAEBVQString@@H@Z");
    g_fmBRect = (FmBRectRaw)GetProcAddress(qtGui,
        "?boundingRect@QFontMetrics@@QEBA?AVQRect@@AEBVQString@@@Z");
    g_fmBRectRect = (FmBRectRectRaw)GetProcAddress(qtGui,
        "?boundingRect@QFontMetrics@@QEBA?AVQRect@@AEBV2@HAEBVQString@@HPEAH@Z");
    g_fmBRectXYWH = (FmBRectXYWHRaw)GetProcAddress(qtGui,
        "?boundingRect@QFontMetrics@@QEBA?AVQRect@@HHHHHAEBVQString@@HPEAH@Z");
    g_fmSize = (FmSizeRaw)GetProcAddress(qtGui,
        "?size@QFontMetrics@@QEBA?AVQSize@@HAEBVQString@@HPEAH@Z");
    g_fmTBRect = (FmTBRectRaw)GetProcAddress(qtGui,
        "?tightBoundingRect@QFontMetrics@@QEBA?AVQRect@@AEBVQString@@@Z");
    g_fmElide = (FmElideRaw)GetProcAddress(qtGui,
        "?elidedText@QFontMetrics@@QEBA?AVQString@@AEBV2@W4TextElideMode@Qt@@HH@Z");
    g_fmfHAdv = (FmFHAdv)GetProcAddress(qtGui,
        "?horizontalAdvance@QFontMetricsF@@QEBANAEBVQString@@H@Z");
    g_fmfBRect = (FmFBRectRaw)GetProcAddress(qtGui,
        "?boundingRect@QFontMetricsF@@QEBA?AVQRectF@@AEBVQString@@@Z");
    g_fmfBRectRect = (FmFBRectRectRaw)GetProcAddress(qtGui,
        "?boundingRect@QFontMetricsF@@QEBA?AVQRectF@@AEBV2@HAEBVQString@@HPEAH@Z");
    g_fmfSize = (FmFSizeRaw)GetProcAddress(qtGui,
        "?size@QFontMetricsF@@QEBA?AVQSizeF@@HAEBVQString@@HPEAH@Z");
    g_fmfTBRect = (FmFTBRectRaw)GetProcAddress(qtGui,
        "?tightBoundingRect@QFontMetricsF@@QEBA?AVQRectF@@AEBVQString@@@Z");
    g_fmfElide = (FmFElideRaw)GetProcAddress(qtGui,
        "?elidedText@QFontMetricsF@@QEBA?AVQString@@AEBV2@W4TextElideMode@Qt@@NH@Z");

    g_fontMeasureReady = fontSymbolsAreValid();
    g_fontHooksInstalled = g_fontMeasureReady;
    if (g_fontHooksInstalled) {
        patchFontModules();
        hookLog("FONT HOOKS INSTALLED: measure ready(slots=%zu)", g_fontHookSlots.size());
    } else {
        hookLog("FONT HOOKS: symbols invalid, measurement disabled");
    }
}

bool isNodeInfoViewWindow(const QWindow *window) {
    return window && window->metaObject() &&
           qstrcmp(window->metaObject()->className(), "NodeInfoViewWindow") == 0;
}

void rememberNodeInfoViewWindow(QWindow *window) {
    if (!isNodeInfoViewWindow(window))
        return;
    for (const QPointer<QWindow> &known : g_nodeInfoWindows) {
        if (known == window)
            return;
    }
    g_nodeInfoWindows.append(QPointer<QWindow>(window));
}

void requestNodeInfoViewUpdates() {
    for (auto it = g_nodeInfoWindows.begin(); it != g_nodeInfoWindows.end();) {
        if (!*it) {
            it = g_nodeInfoWindows.erase(it);
            continue;
        }
        (*it)->requestUpdate();
        ++it;
    }
}

// Qt Quick does not react to QApplication's ApplicationFontChange event.
// QQuickWindow instead listens to QGuiApplication::fontDatabaseChanged. On the
// next scene-graph synchronization Qt marks every QQuickTextInterface dirty,
// rebuilds its layout, and clears the glyph caches. Triggering that existing
// signal path keeps invalidation on Qt Quick's synchronization boundary and
// avoids calling private QQuickText objects from the hook DLL.
void invalidateQtQuickTextLayouts() {
    if (auto *app = QGuiApplication::instance()) {
        QMetaObject::invokeMethod(app, "fontDatabaseChanged",
                                  Qt::DirectConnection);
    }
}

// Refresh newly shown or relaid-out widgets without enumerating Houdini's
// private widget tree.
class RefreshEventFilter final : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject *object, QEvent *event) override {
        const QEvent::Type type = event->type();
        if ((type == QEvent::MouseButtonPress ||
             type == QEvent::MouseButtonDblClick) &&
            event->spontaneous() &&
            g_languageMenuHovered.load(std::memory_order_acquire)) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() == Qt::RightButton) {
                QTimer::singleShot(0, QCoreApplication::instance(),
                                   [] { openHotkeyDialog(); });
                return true;
            }
        }
        if (type == QEvent::KeyRelease && !g_hotkeyDialogOpen) {
            const auto *key = static_cast<QKeyEvent *>(event);
            if (!key->isAutoRepeat() && key->key() == g_toggleKey &&
                key->modifiers() == Qt::NoModifier) {
                toggleLanguage();
                return true;
            }
        }
        if (type == QEvent::Show || type == QEvent::Hide) {
            if (auto *window = qobject_cast<QWindow *>(object)) {
                if (isNodeInfoViewWindow(window)) {
                    rememberNodeInfoViewWindow(window);
                    if (type == QEvent::Show) {
                        window->requestUpdate();
                        const QPointer<QWindow> safeWindow(window);
                        QTimer::singleShot(0, window, [safeWindow] {
                            if (safeWindow)
                                safeWindow->requestUpdate();
                        });
                    }
                }
            }
        }
        if (type == QEvent::FocusIn) {
            if (auto *widget = qobject_cast<QWidget *>(object)) {
                // 任意 QWidget 获得焦点都记录为“正在编辑/操作的控件”；只有
                // 画笔设备正是这个控件时才跳过（它绘制的就是自己的输入内容），
                // 其它控件/标签的画笔设备不是它，照常翻译。
                if (isEditableInputWidget(widget) ||
                    widget->testAttribute(Qt::WA_InputMethodEnabled)) {
                    g_editingActive = true;
                    g_editingWidget = widget;
                }
            }
        } else if (type == QEvent::FocusOut) {
            if (auto *widget = qobject_cast<QWidget *>(object)) {
                if (g_editingWidget == widget) {
                    g_editingActive = false;
                    g_editingWidget = nullptr;
                }
            }
        }
        if (type == QEvent::Show || type == QEvent::Polish ||
            type == QEvent::LayoutRequest || type == QEvent::ActionAdded) {
            if (auto *widget = qobject_cast<QWidget *>(object)) {
                if (widget->isVisible())
                    widget->update();
            }
        }
        return false;
    }
};

// Invalidate visible top-level windows and their children at the Win32 layer.
BOOL CALLBACK ForceRepaintWindow(HWND hwnd, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd))
        return TRUE;
    // Houdini's node-info panels, transient editors and several private UI
    // surfaces are owned top-level windows.  They must be invalidated too;
    // excluding owned windows left them painted in the previous language.
    InvalidateRect(hwnd, nullptr, TRUE);
    RedrawWindow(hwnd, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
    return TRUE;
}

void forceMainWindowRepaint() {
    EnumWindows(ForceRepaintWindow, 0);
}

// Houdini's native panels are UI_Window instances managed by libUI, not Qt
// widget children.  libUI publicly exports this static redraw entry point; it
// drives Houdini's own UI_EVENT_REDRAW path and therefore reaches private
// windows such as the node-info panel.
void redrawAllHoudiniWindows() {
    using RedrawAllWindowsFn = void (*)();
    static RedrawAllWindowsFn redrawAll = []() -> RedrawAllWindowsFn {
        HMODULE libUI = GetModuleHandleW(L"libUI.dll");
        if (!libUI)
            return nullptr;
        return reinterpret_cast<RedrawAllWindowsFn>(GetProcAddress(
            libUI, "?redrawAllWindows@UI_Window@@SAXXZ"));
    }();
    if (redrawAll)
        redrawAll();
}

// Language switching changes only what the paint hooks render.  Houdini's
// custom controls cache font metrics and layout positions, so repainting alone
// can keep the geometry calculated for the previous language.  Follow the same
// sequence used by SpeedTreeChinese: broadcast an application font change to
// invalidate text/layout caches, then repaint once immediately and once after
// deferred layout requests have settled.  Sending the application-level event
// avoids QApplication::allWidgets(), which is unsafe with Houdini's private UI.
void refreshLanguageDisplay() {
    auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app) {
        forceMainWindowRepaint();
        return;
    }

    QEvent fontChange(QEvent::ApplicationFontChange);
    QCoreApplication::sendEvent(app, &fontChange);
    invalidateQtQuickTextLayouts();
    requestNodeInfoViewUpdates();
    redrawAllHoudiniWindows();
    forceMainWindowRepaint();

    QTimer::singleShot(0, app, [] {
        QEvent settledFontChange(QEvent::ApplicationFontChange);
        QCoreApplication::sendEvent(QCoreApplication::instance(),
                                    &settledFontChange);
        invalidateQtQuickTextLayouts();
        requestNodeInfoViewUpdates();
        redrawAllHoudiniWindows();
        forceMainWindowRepaint();
    });
}

void installRefreshFilter() {
    if (!QApplication::instance())
        return;
    static RefreshEventFilter *filter = nullptr;
    if (!filter) {
        filter = new RefreshEventFilter(QApplication::instance());
        QApplication::instance()->installEventFilter(filter);
        hookLog("installRefreshFilter: installed event filter");
    }
    // Houdini may already be idle when the plug-in finishes loading, so force
    // one initial paint. Do not enumerate private Qt widget objects here.
    forceMainWindowRepaint();
}

// Dictionary discovery beside the plug-in DLL.
std::wstring modulePathW(HMODULE module) {
    std::vector<wchar_t> buf(1024);
    while (buf.size() <= 32768) {
        DWORD n = GetModuleFileNameW(module, buf.data(), static_cast<DWORD>(buf.size()));
        if (!n) return L"";
        if (n < buf.size() - 1)
            return std::wstring(buf.data(), n);
        buf.resize(buf.size() * 2);
    }
    return L"";
}

void loadDictionariesFromDir(const std::wstring &dir) {
    QDir trans(QString::fromStdWString(dir) + QStringLiteral("/translations"));
    const QStringList files = trans.entryList(QStringList() << QStringLiteral("*_zh.json"),
                                             QDir::Files, QDir::Name);
    for (const QString &name : files)
        loadTranslationsFromJson(trans.filePath(name));
}

void runOnGuiThread(QApplication *app) {
    const std::wstring path = modulePathW(g_moduleHandle);
    const std::wstring folder = path.empty()
        ? L"" : path.substr(0, path.find_last_of(L"\\/"));
    if constexpr (!kCoverageMarkerMode) {
        if (!folder.empty())
            loadDictionariesFromDir(folder);
    }

    QString hotkeyError;
    g_hotkeyConfigPath = HoudiniChineseHotkey::configPath(
        folder.empty() ? QString() : QString::fromStdWString(folder));
    g_toggleKey = HoudiniChineseHotkey::load(
        g_hotkeyConfigPath, &hotkeyError);

    installNativeMenuEventFilter();
    installHooks();
    installQTextLayoutDrawHook();
    installStyleItemTextHook();
    installUIHelpFeelGetTextHook();
    installFontMeasurementHooks();
    installNodeTextHooks();
    installStaticTextHooks();
    installNodeRenderTextHooks();
    installQtQuickLayoutInputHook();
    installQtQuickTextLayoutHook();
    installUITextPaintHook();
    installUITableTextPaintHooks();
    installRefreshFilter();

    // Phase 3: optional bounded fallback for late-loaded Houdini modules.
    if (!HoudiniHookLifecycle::kEnableDeferredPolling) {
        hookLog("runOnGuiThread: deferred polling disabled");
        return;
    }

    static bool rescanScheduled = false;
    if (!rescanScheduled) {
        rescanScheduled = true;
        auto *timer = new QTimer(app);
        timer->setInterval(HoudiniHookLifecycle::kDeferredScanIntervalMs);
        QObject::connect(timer, &QTimer::timeout, [] {
            patchDrawTextModules();
            patchFontModules();
            installNodeTextHooks();
            installStaticTextHooks();
            installNodeRenderTextHooks();
            installQTextLayoutDrawHook();
            installStyleItemTextHook();
            installUIHelpFeelGetTextHook();
            installUITextPaintHook();
            installUITableTextPaintHooks();
            installQtQuickLayoutInputHook();
            installQtQuickTextLayoutHook();
        });
        timer->start();
        QTimer::singleShot(HoudiniHookLifecycle::kDeferredScanWindowMs, app,
                           [timer] {
                               timer->stop();
                               timer->deleteLater();
                           });
        hookLog("runOnGuiThread: rescan timer started (2s x 60s)");
    }
}

DWORD WINAPI worker(LPVOID) {
    hookLog("worker: starting, waiting for QApplication");
    QApplication *app = nullptr;
    for (int i = 0; i < HoudiniHookLifecycle::kApplicationWaitAttempts; ++i) {
        installNativeMenuActionHooks();
        if (QCoreApplication::instance()) {
            if (i == 0)
                hookLog("worker: QCoreApplication::instance() present");
            app = qobject_cast<QApplication *>(QCoreApplication::instance());
            if (app)
                break;
        }
        Sleep(HoudiniHookLifecycle::kApplicationWaitIntervalMs);
    }
    if (!app) {
        hookLog("worker: no QApplication found before timeout (instance=%p)",
                (void*)QCoreApplication::instance());
        return 1;
    }
    hookLog("worker: QApplication found, scheduling on GUI thread");
    QTimer::singleShot(0, app, [app] { runOnGuiThread(app); });
    return 0;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_moduleHandle = hinst;
        DisableThreadLibraryCalls(hinst);
        if (!isSupportedGuiHost())
            return TRUE;
        hookLog("DllMain: process attach");
        HANDLE h = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
        if (h)
            CloseHandle(h);
    }
    return TRUE;
}
