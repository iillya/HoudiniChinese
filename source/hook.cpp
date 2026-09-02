// ---------------------------------------------------------------------------
// Houdini 中文汉化 - 纯显示层翻译引擎
// .?hook QPainter::drawText） 个重载），在绘制层把控件文本翻译成中文.?// 英文原文始终留在控件 text() / model .?DisplayRole 里，开关只是翻.?// 状.?+ 重绘，不改动任何数据。运行时从宿中Qt6 DLL 解析可用能力.?// 基于 Mari 纯显示层汉化框架移植，适配 Houdini Qt6.?// ---------------------------------------------------------------------------
#include <QtCore/QCoreApplication>
#include <QtCore/QAbstractEventDispatcher>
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
#include <QtCore/QVariant>
#include <QtCore/QList>
#include <QtGui/QPainter>
#include <QtGui/QFontMetrics>
#include <QtGui/QFontMetricsF>
#include <QtGui/QTextOption>
#include <QtGui/QColor>
#include <QtGui/QTextDocument>
#include <QtGui/QStaticText>
#include <QtGui/QTextLayout>
#include <QtGui/QTextItem>
#include <QtGui/QPaintEvent>
#include <QtGui/QPalette>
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
#include "detours/detours.h"

#include <cstdarg>
#include <cstring>
#include <cstdio>
#include <vector>
#include <atomic>
#include <memory>
#include <utility>

namespace {

// ---------------------------------------------------------------------------
// 临时验证日志：记.?drawText 是否.?hook 到（命中次数 + 前若干文本）.?// 写到 %LOCALAPPDATA%\HoudiniChinese\hook_trace.log。仅用于覆盖率验证.?// ---------------------------------------------------------------------------
void hookLog(const char* fmt, ...) {
    wchar_t localPath[32768] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"LOCALAPPDATA", localPath, static_cast<DWORD>(std::size(localPath)));
    if (!length || length >= std::size(localPath)) return;
    const std::wstring directory =
        std::wstring(localPath) + L"\\HoudiniChinese";
    CreateDirectoryW(directory.c_str(), nullptr);
    const std::wstring path = directory + L"\\hook_trace.log";
    char line[512] = {};
    va_list a; va_start(a, fmt); vsnprintf(line, sizeof(line) - 1, fmt, a); va_end(a);
    line[sizeof(line) - 1] = '\0';
    HANDLE f = CreateFileW(path.c_str(), FILE_APPEND_DATA, 3, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD w = 0;
    WriteFile(f, line, (DWORD)strlen(line), &w, nullptr);
    const char nl = '\n'; WriteFile(f, &nl, 1, &w, nullptr);
    CloseHandle(f);
}

// 英文原文 -> 中文 （精确匹配）
QHash<QString, QString> g_translations;
std::atomic_bool g_enabled{true};
bool g_hooksInstalled = false;
std::atomic<int> g_drawCallCount{0};
std::atomic<int> g_drawHitCount{0};
HMODULE g_moduleHandle = nullptr;

// ---------------------------------------------------------------------------
// 词典加载：读.?DLL 同目.?translations/*_zh.json，合并词库.?// 格式：{ "translations": { "English": "中文", ... } }
// ---------------------------------------------------------------------------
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

// 统一翻译查询：精.?-> 助记.?&)/状态后缀(*)还原.?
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
QHash<QString, bool> g_seenWidgetClasses;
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
    // 覆盖率验证：统计 drawText 调用与命中.?
    ++g_drawCallCount;
    if (!g_enabled)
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
    // ============================ 覆盖率验.?============================
    // 临时：给 hook 到的可翻译英文文本加 "汉 " 前缀，用于验.?drawText
    // 覆盖了多少界面文字。过滤纯数.?单位，避免刷屏。词典翻译接管后
    // 应改.?lookupTranslation(text) 逻辑.?    // ====================================================================
    // 廉价过滤：纯数.?单位几乎不可能是 UI 标签.?
    {
        bool allValue = true;
        for (QChar ch : trimmed) {
            if (ch.isDigit() || ch == QLatin1Char('.') || ch == QLatin1Char(',') ||
                ch == QLatin1Char('%') || ch == QLatin1Char('-') ||
                ch == QLatin1Char('+') || ch == QLatin1Char('e') ||
                ch == QLatin1Char('E') || ch == QLatin1Char(' '))
                continue;
            allValue = false;
            break;
        }
        if (allValue)
            return {};
    }
    // 菜单栏文本带 & 助记符（.?"&File"），跳过前导 & 后再判首字母.?
    QString head = trimmed;
    while (head.startsWith(QLatin1Char('&')))
        head.remove(0, 1);
    if (trimmed.size() >= 2 && !head.isEmpty() && head.at(0).isLetter())
    {
        ++g_drawHitCount;
        if (g_drawHitCount.load() <= 400)
            hookLog("HIT[%d]: '%s'", g_drawHitCount.load(),
                    trimmed.toUtf8().constData());
        return QStringLiteral("汉 ") + trimmed;
    }
    return {};
}

// ---------------------------------------------------------------------------
// 可编辑输入控件检测：用户在输入框/文本框敲的内容不应被翻译（那是用户数据，
// 不是 UI 标签）。QLineEdit / QSpinBox / 可编.?QComboBox / 非只.?QTextEdit.?// QPlainTextEdit 都属于这一类.?// ---------------------------------------------------------------------------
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

// 带控件上下文的翻译：可编辑输入控件直接跳过（返回空），不翻译用户输入.?// 通过 QPainter::device()（QT6 .?widget()）动态取得正在绘制的控件.?
bool isFocusedEditValue(const QString &text) {
    if (text.isEmpty())
        return false;
    QApplication *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    QWidget *fw = app ? app->focusWidget() : nullptr;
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

// ---------------------------------------------------------------------------
// QFontMetrics 测量钩子：布局用英文原文算 sizeHint，纯绘制层翻译后中文.?// 英文更宽，会截断/错位。这里在"测量"边界把文本翻译成中文，让 layout /
// elide 看到的是中文宽度，界面布局才正确。翻译命中时额外加一个中文字.?// 的宽度余量，避免中文顶到边缘。基.?Mari 移植，适配 Qt6.?// ---------------------------------------------------------------------------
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
int cjkPadF(const QFontMetricsF *fm) {
    if (g_fmfHAdv) {
        const qreal w = g_fmfHAdv(fm, QStringLiteral("中"), -1);
        if (w > 0) return (int)w;
    }
    return (int)fm->height();
}

int hookedFontHAdv(const QFontMetrics *fm, const QString &text, int len) {
    QString t = text;
    QString tr = measureText(text);
    if (!tr.isEmpty()) t = tr;
    if (len >= 0 && len > t.size()) len = static_cast<int>(t.size());
    if (g_fmHAdv) return g_fmHAdv(fm, t, len) + (tr.isEmpty() ? 0 : cjkPad(fm));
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
    if (len >= 0 && len > t.size()) len = static_cast<int>(t.size());
    if (g_fmfHAdv) return g_fmfHAdv(fm, t, len) + (tr.isEmpty() ? 0 : cjkPadF(fm));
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

// ---------------------------------------------------------------------------
// QPainter::drawText .?8 个重载（Qt6 符号名与 Mari Qt5 一致，已验证）
// ---------------------------------------------------------------------------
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

std::atomic<int> g_styleTextHitCount{0};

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

    if (!translated.isEmpty()) {
        const int hit = ++g_styleTextHitCount;
        if (hit <= 400)
            hookLog("STYLEHIT[%d]: '%s'", hit,
                    text.toUtf8().constData());
    }
    StyleDrawItemText original = g_styleDrawItemTextVtableOriginal
        ? g_styleDrawItemTextVtableOriginal : g_styleDrawItemText;
    if (original)
        original(self, painter, rect, flags, palette, enabled,
                 translated.isEmpty() ? text : translated, role);
}

// QTextLayout::draw is the actual text painting path used by Qt item views and
// rich text controls. Hooking it lets list/tree/table items join the coverage
// test even though QPainter::drawText is not called.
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
    const QString source = self->text();
    const QString translated = displayTranslation(source);
    if (translated.isEmpty()) {
        g_qtextLayoutDraw(self, painter, pos, selections, clip);
        return;
    }
    QTextLayout layout(translated, self->font());
    layout.setTextOption(self->textOption());
    layout.beginLayout();
    layout.createLine();
    layout.endLayout();
    layout.draw(painter, pos);
}



void hookedDrawPoint(QPainter *p, const QPoint &pt, const QString &text) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    g_drawPoint(p, pt, t.isEmpty() ? text : t);
}
void hookedDrawPointF(QPainter *p, const QPointF &pt, const QString &text) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    g_drawPointF(p, pt, t.isEmpty() ? text : t);
}
void hookedDrawPointF2(QPainter *p, const QPointF &pt, const QString &text, int flags, int just) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    g_drawPointF2(p, pt, t.isEmpty() ? text : t, flags, just);
}
void hookedDrawRect(QPainter *p, const QRect &r, int flags, const QString &text, QRect *br) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    g_drawRect(p, r, flags, t.isEmpty() ? text : t, br);
}
void hookedDrawRectFOption(QPainter *p, const QRectF &r, const QString &text, const QTextOption &opt) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    g_drawRectFOption(p, r, t.isEmpty() ? text : t, opt);
}
void hookedDrawRectFAlign(QPainter *p, const QRectF &r, int flags, const QString &text, QRectF *br) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    g_drawRectFAlign(p, r, flags, t.isEmpty() ? text : t, br);
}
void hookedDrawXY(QPainter *p, int x, int y, const QString &text) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    g_drawXY(p, x, y, t.isEmpty() ? text : t);
}
void hookedDrawXYWH(QPainter *p, int x, int y, int w, int h, int flags, const QString &text, QRect *br) {
    QString t = displayTranslationForDevice(p ? p->device() : nullptr, text);
    g_drawXYWH(p, x, y, w, h, flags, t.isEmpty() ? text : t, br);
}

// ---------------------------------------------------------------------------
// 节点图文本（Mari 同款思路）：Houdini 网络编辑器的节点标题/端口文本.?// QGraphicsSimpleTextItem / QGraphicsTextItem .?paint，而不.?QPainter::
// drawText，所.?drawText 钩子抓不到。这.?hook 这两中paint，翻译后临时.?// 一中item 再画，并按宽度居中右对齐保持布局。（纯显示层，不改数据。）
// ---------------------------------------------------------------------------
using GraphicsSimpleTextPaint = void (*)(QGraphicsSimpleTextItem *, QPainter *,
                                         const QStyleOptionGraphicsItem *, QWidget *);
using GraphicsTextPaint = void (*)(QGraphicsTextItem *, QPainter *,
                                   const QStyleOptionGraphicsItem *, QWidget *);

GraphicsSimpleTextPaint g_graphicsSimpleTextPaint = nullptr;
GraphicsTextPaint g_graphicsTextPaint = nullptr;
bool g_nodeTextHookInstalled = false;

// 取模块文件名（base name），用于定位哪个 DLL 的节点文本被 hook.?
std::wstring moduleBaseName(HMODULE mod) {
    std::vector<wchar_t> buf(1024);
    if (!GetModuleFileNameW(mod, buf.data(), (DWORD)buf.size()))
        return L"";
    std::wstring path(buf.data());
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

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
    { // 覆盖率诊断：节点文本命中（限制前 40 条，避免刷屏）
        static int nodeHits = 0;
        if (nodeHits < 40) {
            ++nodeHits;
            hookLog("NODEHIT[%d]: '%s'", nodeHits, self->text().toUtf8().constData());
        }
    }
    QGraphicsSimpleTextItem translatedItem(display);
    translatedItem.setFont(self->font());
    translatedItem.setBrush(self->brush());
    translatedItem.setPen(self->pen());
    // 按文本宽度水平居中，避免换中文后标题/名称偏移.?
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
    { // 覆盖率诊断：节点文本命中（限制前 40 条，避免刷屏）
        static int nodeHitsText = 0;
        if (nodeHitsText < 40) {
            ++nodeHitsText;
            hookLog("NODEHITTEXT[%d]: '%s'", nodeHitsText,
                    self->toPlainText().toUtf8().constData());
        }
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

// ---------------------------------------------------------------------------
// 提示 / 参数帮助文本：富文本面板.?QTextDocument::setHtml/setPlainText/
// setMarkdown（不.?drawText），所.?drawText 钩子抓不到。Hook 这三个内容入口，
// 覆盖测试里给内容加「汉 」标记（并记录原文），确认抓到了提示文本.?// ---------------------------------------------------------------------------
using SetHtmlFn     = void (*)(QTextDocument *, const QString &);
using SetPlainFn    = void (*)(QTextDocument *, const QString &);
using SetMarkdownFn = void (*)(QTextDocument *, const QString &,
                               QFlags<QTextDocument::MarkdownFeature>);

SetHtmlFn     g_setHtml     = nullptr;
SetPlainFn    g_setPlain    = nullptr;
SetMarkdownFn g_setMarkdown = nullptr;

// 文本里含 ASCII 字母、且不含中文、长.?=2 —.?视为可翻译（覆盖测试）.?
bool looksTranslatable(const QString &text) {
    if (text.isEmpty() || containsCjk(text))
        return false;
    bool hasAscii = false;
    for (QChar ch : text) {
        const ushort u = ch.unicode();
        if (u < 128 && ch.isLetter()) { hasAscii = true; break; }
    }
    return hasAscii;
}

void hookedSetHtml(QTextDocument *self, const QString &html) {
    if (!self || !g_setHtml)
        return;
    QString out = html;
    if (looksTranslatable(html)) {
        hookLog("TIP[setHtml]: '%s'", html.left(200).toUtf8().constData());
        out = QStringLiteral("汉 ") + html;
        g_setHtml(self, out);
        return;
    }
    g_setHtml(self, html);
}

void hookedSetPlainText(QTextDocument *self, const QString &text) {
    if (!self || !g_setPlain)
        return;
    QString out = text;
    if (looksTranslatable(text)) {
        hookLog("TIP[setPlainText]: '%s'", text.left(200).toUtf8().constData());
        out = QStringLiteral("汉 ") + text;
        g_setPlain(self, out);
        return;
    }
    g_setPlain(self, text);
}

void hookedSetMarkdown(QTextDocument *self, const QString &text,
                       QFlags<QTextDocument::MarkdownFeature> feature) {
    if (!self || !g_setMarkdown)
        return;
    QString out = text;
    if (looksTranslatable(text)) {
        hookLog("TIP[setMarkdown]: '%s'", text.left(200).toUtf8().constData());
        out = QStringLiteral("汉 ") + text;
        g_setMarkdown(self, out, feature);
        return;
    }
    g_setMarkdown(self, text, feature);
}

// ---------------------------------------------------------------------------
// 节点文字：网络编辑器.?RE 的“新 UI 路径”（RE_WindowDrawablePainter 继承
// QStylePainter/QPainter），节点标题/名称很可能是 QPainter::drawStaticText
// 静态文本（不经 QPainter::drawText，所.?drawText 钩子抓不到）。Hook 之.?// ---------------------------------------------------------------------------
using DrawStaticTextPF = void (*)(QPainter *, const QPointF &, const QStaticText &);
using DrawStaticTextP  = void (*)(QPainter *, const QPoint &, const QStaticText &);

DrawStaticTextPF g_drawStaticTextPF = nullptr;
DrawStaticTextP  g_drawStaticTextP  = nullptr;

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
    { // 覆盖率诊断：节点静态文本命中
        static int nodeHits = 0;
        if (nodeHits < 60) {
            ++nodeHits;
            hookLog("NODEHIT[%d]: '%s'", nodeHits, original.toUtf8().constData());
        }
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
    if (!qtGui || g_qtextLayoutDraw)
        return g_qtextLayoutDraw != nullptr;
    void *orig = reinterpret_cast<void *>(GetProcAddress(qtGui,
        "?draw@QTextLayout@@QEBAXPEAVQPainter@@AEBVQPointF@@AEBV?$QList@UFormatRange@QTextLayout@@@@AEBVQRectF@@@Z"));
    if (!orig)
        return false;
    g_qtextLayoutDraw = reinterpret_cast<QTextLayoutDrawFn>(orig);
    for (HMODULE mod : loadedModules()) {
        if (mod == g_moduleHandle)
            continue;
        replaceImportInModule(mod, g_hookSlots, orig,
                              reinterpret_cast<void *>(&hookedQTextLayoutDraw));
    }
    hookLog("QTextLayoutDrawHook: installed %p slots=%zu", orig, g_hookSlots.size());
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

using REPutStringViewFn = void (*)(void *, void *, const void *, void *);
using REPutMultiLineFn = void (*)(void *, const char *);
REPutStringViewFn g_rePutStringView = nullptr;
REPutMultiLineFn g_rePutMultiLine = nullptr;

void hookedREPutStringView(void *self, void *font, const void *view, void *transform) {
    if (view) {
        const char *const *v = static_cast<const char *const *>(view);
        const char *start = v[0];
        const char *end = v[1];
        if (start && end && end > start && *start) {
            const int len = static_cast<int>(end - start);
            hookLog("REPUTSTRINGVIEW: '%.*s'", len, start);
        }
    }
    if (g_rePutStringView)
        g_rePutStringView(self, font, view, transform);
}

void hookedREPutMultiLine(void *self, const char *text) {
    if (text && *text)
        hookLog("REPUTMULTILINE: '%s'", text);
    if (g_rePutMultiLine)
        g_rePutMultiLine(self, text);
}

using REPutStringFn = void (*)(void *, const char *);
using REPutString2Fn = void (*)(void *, const char *, const char *);
using REPutStringFontFn = void (*)(void *, void *, const char *, const char *, void *);
REPutStringFn g_rePutString = nullptr;
REPutString2Fn g_rePutString2 = nullptr;
REPutStringFontFn g_rePutStringFont = nullptr;

void hookedREPutString(void *self, const char *text) {
    if (text && *text)
        hookLog("REPUTSTRING: '%s'", text);
    if (g_rePutString)
        g_rePutString(self, text);
}

void hookedREPutString2(void *self, const char *text, const char *text2) {
    if (text && *text)
        hookLog("REPUTSTRING2: '%s'", text);
    if (g_rePutString2)
        g_rePutString2(self, text, text2);
}

void hookedREPutStringFont(void *self, void *font, const char *text,
                           const char *text2, void *transform) {
    if (text && *text)
        hookLog("REPUTSTRINGFONT: '%s'", text);
    if (g_rePutStringFont)
        g_rePutStringFont(self, font, text, text2, transform);
}

void installReputStringHooks() {
    HMODULE re = GetModuleHandleW(L"libRE.dll");
    if (!re)
        return;
    void *put = reinterpret_cast<void *>(GetProcAddress(re,
        "?putString@RE_RenderUI@@QEAAXPEBD@Z"));
    void *put2 = reinterpret_cast<void *>(GetProcAddress(re,
        "?putString@RE_RenderUI@@QEAAXPEBD0@Z"));
    void *putFont = reinterpret_cast<void *>(GetProcAddress(re,
        "?putString@RE_RenderUI@@QEAAXAEAVRE_Font@@PEBD1PEAVtransform@UT_Unicode@@@Z"));
    if (put && !g_rePutString) {
        g_rePutString = reinterpret_cast<REPutStringFn>(put);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, put,
                                      reinterpret_cast<void *>(&hookedREPutString));
    }
    if (put2 && !g_rePutString2) {
        g_rePutString2 = reinterpret_cast<REPutString2Fn>(put2);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, put2,
                                      reinterpret_cast<void *>(&hookedREPutString2));
    }
    if (putFont && !g_rePutStringFont) {
        g_rePutStringFont = reinterpret_cast<REPutStringFontFn>(putFont);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, putFont,
                                      reinterpret_cast<void *>(&hookedREPutStringFont));
    }
      void *putView = reinterpret_cast<void *>(GetProcAddress(re,
          "?putString@RE_RenderUI@@QEAAXAEAVRE_Font@@AEBVUT_StringView@@PEAVtransform@UT_Unicode@@@Z"));
      void *putMulti = reinterpret_cast<void *>(GetProcAddress(re,
          "?putMultiLineString@RE_RenderUI@@QEAAXPEBD@Z"));
      if (putView && !g_rePutStringView) {
          g_rePutStringView = reinterpret_cast<REPutStringViewFn>(putView);
          for (HMODULE mod : loadedModules())
              if (mod != g_moduleHandle)
                  replaceImportInModule(mod, g_hookSlots, putView,
                                        reinterpret_cast<void *>(&hookedREPutStringView));
      }
      if (putMulti && !g_rePutMultiLine) {
          g_rePutMultiLine = reinterpret_cast<REPutMultiLineFn>(putMulti);
          for (HMODULE mod : loadedModules())
              if (mod != g_moduleHandle)
                  replaceImportInModule(mod, g_hookSlots, putMulti,
                                        reinterpret_cast<void *>(&hookedREPutMultiLine));
      }
    hookLog("installReputStringHooks: put=%p put2=%p putFont=%p putView=%p putMulti=%p", put, put2, putFont, putView, putMulti);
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

template <typename Function>
bool attachInlineHook(Function &original, Function replacement) {
    if (!isExecutableAddress(reinterpret_cast<void *>(original))) {
        original = nullptr;
        return false;
    }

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
            else if (GetLastError() != ERROR_INVALID_PARAMETER)
                ready = false;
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
                static std::atomic<int> quickHits{0};
                const int hit = ++quickHits;
                if (hit <= 400)
                    hookLog("QQUICKHIT[%d]: '%s'", hit,
                            layout->text().left(200).toUtf8().constData());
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

    static std::atomic<int> layoutHits{0};
    const int hit = ++layoutHits;
    if (hit <= 400) {
        hookLog("QQUICKLAYOUT[%d]: '%s'", hit,
                source.left(200).toUtf8().constData());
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

using QSGAddTextDocumentFn = void (*)(void *, const QPointF &, const QTextDocument *,
                                      int, int);
QSGAddTextDocumentFn g_qsgAddTextDocument = nullptr;

void hookedQSGAddTextDocument(void *self, const QPointF &pos, const QTextDocument *doc,
                              int a, int b) {
    if (doc) {
        const QString txt = doc->toPlainText();
        if (!txt.isEmpty())
            hookLog("QSGTEXTDOC: '%s'", txt.left(200).toUtf8().constData());
    }
    if (g_qsgAddTextDocument)
        g_qsgAddTextDocument(self, pos, doc, a, b);
}

void installQSGTextNodeHooks() {
    HMODULE quick = GetModuleHandleW(L"Qt6Quick.dll");
    if (!quick)
        return;
    void *docFn = reinterpret_cast<void *>(GetProcAddress(quick,
        "?addTextDocument@QSGTextNode@@QEAAXVQPointF@@PEAVQTextDocument@@HH@Z"));
    if (docFn && !g_qsgAddTextDocument) {
        g_qsgAddTextDocument = reinterpret_cast<QSGAddTextDocumentFn>(docFn);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, docFn,
                                      reinterpret_cast<void *>(&hookedQSGAddTextDocument));
    }
    hookLog("installQSGTextNodeHooks: doc=%p", docFn);
}

struct UtStringHolderView {
    const char *data;
    int32_t length;
    uint32_t hash;
};

using UIStringListAddStringFn = int (*)(void *, const void *, bool);
UIStringListAddStringFn g_uiRichAddString = nullptr;
UIStringListAddStringFn g_uiStringAddString = nullptr;

int hookedUIRichAddString(void *self, const void *holder, bool flag) {
    if (holder) {
        const auto *h = static_cast<const UtStringHolderView *>(holder);
        if (h->data && h->length > 0)
            hookLog("UIRICHSTRING: '%.*s'", h->length, h->data);
    }
    return g_uiRichAddString(self, holder, flag);
}

int hookedUIStringAddString(void *self, const void *holder, bool flag) {
    if (holder) {
        const auto *h = static_cast<const UtStringHolderView *>(holder);
        if (h->data && h->length > 0)
            hookLog("UILISTSTRING: '%.*s'", h->length, h->data);
    }
    return g_uiStringAddString(self, holder, flag);
}

void installUIStringListHooks() {
    HMODULE ui = GetModuleHandleW(L"libUI.dll");
    if (!ui)
        return;
    void *rich = reinterpret_cast<void *>(GetProcAddress(ui,
        "?addString@UI_RichStringList@@UEAAHAEBVUT_StringHolder@@_N@Z"));
    void *plain = reinterpret_cast<void *>(GetProcAddress(ui,
        "?addString@UI_StringList@@UEAAHAEBVUT_StringHolder@@_N@Z"));
    if (rich && !g_uiRichAddString) {
        g_uiRichAddString = reinterpret_cast<UIStringListAddStringFn>(rich);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, rich,
                                      reinterpret_cast<void *>(&hookedUIRichAddString));
    }
    if (plain && !g_uiStringAddString) {
        g_uiStringAddString = reinterpret_cast<UIStringListAddStringFn>(plain);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, plain,
                                      reinterpret_cast<void *>(&hookedUIStringAddString));
    }
    hookLog("installUIStringListHooks: rich=%p plain=%p", rich, plain);
}

struct UtStringArrayView {
    UtStringHolderView *items;
    uint64_t capacity;
    int64_t size;
};

using UIStringListCtorFn = void *(*)(void *, const void *);
using UIStringListInitFn = void (*)(void *, const void *);
UIStringListCtorFn g_uiRichCtor = nullptr;
UIStringListCtorFn g_uiPlainCtor = nullptr;
UIStringListInitFn g_uiPlainInit = nullptr;

void logUtStringArray(const void *arrayRef, const char *tag) {
    if (!arrayRef) return;
    const auto *arr = static_cast<const UtStringArrayView *>(arrayRef);
    if (!arr->items || arr->size <= 0)
        return;
    const int64_t n = arr->size > 100 ? 100 : arr->size;
    for (int64_t i = 0; i < n; ++i) {
        const auto &h = arr->items[i];
        if (h.data && h.length > 0)
            hookLog("%s[%lld]: '%.*s'", tag, (long long)i, h.length, h.data);
    }
}

void *hookedUIRichCtor(void *self, const void *arrayRef) {
    logUtStringArray(arrayRef, "UIRICHARRAY");
    return g_uiRichCtor(self, arrayRef);
}

void *hookedUIPlainCtor(void *self, const void *arrayRef) {
    logUtStringArray(arrayRef, "UIPLAINARRAY");
    return g_uiPlainCtor(self, arrayRef);
}

void hookedUIPlainInit(void *self, const void *arrayRef) {
    logUtStringArray(arrayRef, "UIPLAININIT");
    g_uiPlainInit(self, arrayRef);
}

void installUIStringArrayHooks() {
    HMODULE ui = GetModuleHandleW(L"libUI.dll");
    if (!ui)
        return;
    void *richCtor = reinterpret_cast<void *>(GetProcAddress(ui,
        "??0UI_RichStringList@@QEAA@PEBVUT_StringArray@@@Z"));
    void *plainCtor = reinterpret_cast<void *>(GetProcAddress(ui,
        "??0UI_StringList@@QEAA@PEBVUT_StringArray@@@Z"));
    void *plainInit = reinterpret_cast<void *>(GetProcAddress(ui,
        "?init@UI_StringList@@AEAAXPEBVUT_StringArray@@@Z"));
    if (richCtor && !g_uiRichCtor) {
        g_uiRichCtor = reinterpret_cast<UIStringListCtorFn>(richCtor);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, richCtor,
                                      reinterpret_cast<void *>(&hookedUIRichCtor));
    }
    if (plainCtor && !g_uiPlainCtor) {
        g_uiPlainCtor = reinterpret_cast<UIStringListCtorFn>(plainCtor);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, plainCtor,
                                      reinterpret_cast<void *>(&hookedUIPlainCtor));
    }
    if (plainInit && !g_uiPlainInit) {
        g_uiPlainInit = reinterpret_cast<UIStringListInitFn>(plainInit);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, plainInit,
                                      reinterpret_cast<void *>(&hookedUIPlainInit));
    }
    hookLog("installUIStringArrayHooks: richCtor=%p plainCtor=%p plainInit=%p",
            richCtor, plainCtor, plainInit);
}

using UITextCtorFn = void *(*)(void *, const char *, int);
UITextCtorFn g_uiTextCtor = nullptr;
UITextCtorFn g_uiIconTextCtor = nullptr;

using UITextPaintFn = void (*)(void *, QStylePainter *, const QRect &, void *);
using UITextGetTextFn = const char *(*)(const void *);
using UITextSetTextFn = void (*)(void *, const char *);
UITextPaintFn g_uiTextPaint = nullptr;
UITextGetTextFn g_uiTextGetText = nullptr;
UITextSetTextFn g_uiTextSetText = nullptr;
UITextPaintFn g_uiTableTextPaint = nullptr;
UITextPaintFn g_uiTableIconTextPaint = nullptr;
std::atomic<int> g_uiTextPaintHitCount{0};

void paintTranslatedUIText(void *self, QStylePainter *painter,
                           const QRect &rect, void *data,
                           UITextPaintFn originalPaint, const char *tag) {
    if (!originalPaint || !g_uiTextGetText || !g_uiTextSetText || !self) {
        if (originalPaint)
            originalPaint(self, painter, rect, data);
        return;
    }

    const char *source = g_uiTextGetText(self);
    if (!source || !*source) {
        originalPaint(self, painter, rect, data);
        return;
    }

    const std::string original(source);
    const bool previous = g_allowHoudiniUiText;
    g_allowHoudiniUiText = true;
    const QString translated = displayTranslation(QString::fromUtf8(source));
    g_allowHoudiniUiText = previous;
    if (translated.isEmpty()) {
        originalPaint(self, painter, rect, data);
        return;
    }

    const QByteArray utf8 = translated.toUtf8();
    const int hit = ++g_uiTextPaintHitCount;
    if (hit <= 500)
        hookLog("%s[%d]: '%s'", tag, hit, original.c_str());
    g_uiTextSetText(self, utf8.constData());
    originalPaint(self, painter, rect, data);
    g_uiTextSetText(self, original.c_str());
}

void hookedUITextPaint(void *self, QStylePainter *painter,
                       const QRect &rect, void *data) {
    paintTranslatedUIText(self, painter, rect, data, g_uiTextPaint,
                          "UITEXTPAINTHIT");
}

void hookedUITableTextPaint(void *self, QStylePainter *painter,
                            const QRect &rect, void *data) {
    paintTranslatedUIText(self, painter, rect, data, g_uiTableTextPaint,
                          "UITABLETEXTHIT");
}

void hookedUITableIconTextPaint(void *self, QStylePainter *painter,
                                const QRect &rect, void *data) {
    paintTranslatedUIText(self, painter, rect, data, g_uiTableIconTextPaint,
                          "UITABLEICONTEXTHIT");
}

bool patchUITextPaintVtable(HMODULE ui, const char *vtableSymbol,
                           const char *paintSymbol, void *hook,
                           UITextPaintFn &original, const char *tag) {
    void **vtable = reinterpret_cast<void **>(GetProcAddress(ui, vtableSymbol));
    void *paint = reinterpret_cast<void *>(GetProcAddress(ui, paintSymbol));
    if (!vtable || !paint) {
        hookLog("%s: missing vtable=%p paint=%p", tag, vtable, paint);
        return false;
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
        hookLog("%s: vtable patched slot=%zu", tag, i);
        return true;
    }
    hookLog("%s: paint slot not found", tag);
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
    void *getText = reinterpret_cast<void *>(GetProcAddress(ui,
        "?getText@UI_Text@@UEBAPEBDXZ"));
    void *setText = reinterpret_cast<void *>(GetProcAddress(ui,
        "?setText@UI_Text@@QEAAXPEBD@Z"));
    if (!vtable || !paint || !getText || !setText) {
        hookLog("UITextPaintHook: missing vtable=%p paint=%p get=%p set=%p",
                vtable, paint, getText, setText);
        return false;
    }
    g_uiTextPaint = reinterpret_cast<UITextPaintFn>(paint);
    g_uiTextGetText = reinterpret_cast<UITextGetTextFn>(getText);
    g_uiTextSetText = reinterpret_cast<UITextSetTextFn>(setText);

    // SI_Tree calls UI_Text::paint directly through libSI.dll's import table,
    // not through UI_Text's vtable. Patch those direct callers as well; the
    // callback and temporary text substitution remain exactly the same.
    for (HMODULE mod : loadedModules()) {
        if (mod == g_moduleHandle)
            continue;
        if (replaceImportInModule(mod, g_hookSlots, paint,
                                  reinterpret_cast<void *>(&hookedUITextPaint)))
            hookLog("UITextPaintHook: IAT patched %S",
                    moduleBaseName(mod).c_str());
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
        g_uiTableTextPaint, "UITableTextPaintHook");
    patchUITextPaintVtable(ui,
        "??_7?$UI_TableListEntryBase@VUI_IconText@@@@6BUI_IconText@@@",
        "?paint@?$UI_TableListEntryBase@VUI_IconText@@@@UEAAXAEAVQStylePainter@@AEBVQRect@@PEAX@Z",
        reinterpret_cast<void *>(&hookedUITableIconTextPaint),
        g_uiTableIconTextPaint, "UITableIconTextPaintHook");
}

void *hookedUITextCtor(void *self, const char *text, int justification) {
    if (text && *text)
        hookLog("UITEXT: '%s'", text);
    return g_uiTextCtor(self, text, justification);
}

void *hookedUIIconTextCtor(void *self, const char *text, int justification) {
    if (text && *text)
        hookLog("UIICONTEXT: '%s'", text);
    return g_uiIconTextCtor(self, text, justification);
}

using REPaintEventFn = void (*)(void *, QPaintEvent *);
REPaintEventFn g_origREPaintEvent = nullptr;

void hookedREPaintEvent(void *self, QPaintEvent *ev) {
    if (self) {
        auto *obj = static_cast<QObject *>(self);
        if (obj->metaObject())
            hookLog("REPAINT: class=%s", obj->metaObject()->className());
    }
    if (g_origREPaintEvent)
        g_origREPaintEvent(self, ev);
}

void installREPainterPaintEventHook(QWidget *w) {
    if (!w || !w->metaObject())
        return;
    const QString cls = QString::fromLatin1(w->metaObject()->className());
    if (!cls.contains(QStringLiteral("RE_QPainterDrawable")))
        return;
    hookLog("REPAINTCANDIDATE: class=%s", qPrintable(cls));
    if (w->property("qt_chinese_repaint_hooked").toBool())
        return;
    HMODULE re = GetModuleHandleW(L"libRE.dll");
    if (!re) {
        hookLog("REPAINTCANDIDATE: libRE.dll missing");
        return;
    }
    void *orig = reinterpret_cast<void *>(GetProcAddress(re,
        "?paintEvent@RE_QPainterDrawable@@MEAAXPEAVQPaintEvent@@@Z"));
    if (!orig) {
        hookLog("REPAINTCANDIDATE: paintEvent symbol missing");
        return;
    }
    void **vtable = *reinterpret_cast<void ***>(w);
    bool found = false;
    for (int i = 0; i < 128; ++i) {
        if (vtable[i] == orig) {
            found = true;
            DWORD oldProtect = 0;
            if (VirtualProtect(&vtable[i], sizeof(void *), PAGE_READWRITE, &oldProtect)) {
                g_origREPaintEvent = reinterpret_cast<REPaintEventFn>(orig);
                vtable[i] = reinterpret_cast<void *>(&hookedREPaintEvent);
                VirtualProtect(&vtable[i], sizeof(void *), oldProtect, &oldProtect);
                FlushInstructionCache(GetCurrentProcess(), &vtable[i], sizeof(void *));
                w->setProperty("qt_chinese_repaint_hooked", true);
                hookLog("REPAINTHOOK: vtable[%d] hooked class=%s", i, qPrintable(cls));
            }
            break;
        }
    }
}

void installUITextCtorHooks() {
    HMODULE ui = GetModuleHandleW(L"libUI.dll");
    if (!ui)
        return;
    void *textCtor = reinterpret_cast<void *>(GetProcAddress(ui,
        "??0UI_Text@@QEAA@PEBDW4UI_Justification@@@Z"));
    void *iconTextCtor = reinterpret_cast<void *>(GetProcAddress(ui,
        "??0UI_IconText@@QEAA@PEBDW4UI_Justification@@@Z"));
    if (textCtor && !g_uiTextCtor) {
        g_uiTextCtor = reinterpret_cast<UITextCtorFn>(textCtor);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, textCtor,
                                      reinterpret_cast<void *>(&hookedUITextCtor));
    }
    if (iconTextCtor && !g_uiIconTextCtor) {
        g_uiIconTextCtor = reinterpret_cast<UITextCtorFn>(iconTextCtor);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, iconTextCtor,
                                      reinterpret_cast<void *>(&hookedUIIconTextCtor));
    }
    hookLog("installUITextCtorHooks: text=%p iconText=%p", textCtor, iconTextCtor);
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

// ---------------------------------------------------------------------------
// 节点图文.?hook：解.?Qt6 .?QGraphicsSimpleTextItem/QGraphicsTextItem
// paint，替换所有已加载模块导入表里指向它们的槽（幂等）。节点图模块可能
// 在工程打开后才加载，所以也放进周期性重扫。返回是否至少打中一处.?// ---------------------------------------------------------------------------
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
            if (replaceImportInModule(mod, g_hookSlots, origSimple,
                                      reinterpret_cast<void *>(&hookedGraphicsSimpleTextPaint)))
                hookLog("installNodeTextHooks: patched simple-%S",
                        moduleBaseName(mod).c_str());
        }
    }
    void *origText = reinterpret_cast<void *>(GetProcAddress(qtWidgets,
        "?paint@QGraphicsTextItem@@UEAAXPEAVQPainter@@PEBVQStyleOptionGraphicsItem@@PEAVQWidget@@@Z"));
    if (origText) {
        g_graphicsTextPaint = reinterpret_cast<GraphicsTextPaint>(origText);
        for (HMODULE mod : loadedModules()) {
            if (mod == g_moduleHandle)
                continue;
            if (replaceImportInModule(mod, g_hookSlots, origText,
                                      reinterpret_cast<void *>(&hookedGraphicsTextPaint)))
                hookLog("installNodeTextHooks: patched text-%S",
                        moduleBaseName(mod).c_str());
        }
    }
    return true;
}

// Hook QTextDocument::setHtml/setPlainText/setMarkdown（提.?帮助面板内容入口）.?
void installTooltipHooks() {
    HMODULE qtGui = GetModuleHandleW(L"Qt6Gui.dll");
    if (!qtGui)
        return;
    void *h = GetProcAddress(qtGui,
        "?setHtml@QTextDocument@@QEAAXAEBVQString@@@Z");
    if (h && !g_setHtml) {
        g_setHtml = reinterpret_cast<SetHtmlFn>(h);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, h,
                                      reinterpret_cast<void *>(&hookedSetHtml));
    }
    void *p = GetProcAddress(qtGui,
        "?setPlainText@QTextDocument@@QEAAXAEBVQString@@@Z");
    if (p && !g_setPlain) {
        g_setPlain = reinterpret_cast<SetPlainFn>(p);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, p,
                                      reinterpret_cast<void *>(&hookedSetPlainText));
    }
    void *m = GetProcAddress(qtGui,
        "?setMarkdown@QTextDocument@@QEAAXAEBVQString@@V?$QFlags@W4MarkdownFeature@QTextDocument@@@@@Z");
    if (m && !g_setMarkdown) {
        g_setMarkdown = reinterpret_cast<SetMarkdownFn>(m);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, m,
                                      reinterpret_cast<void *>(&hookedSetMarkdown));
    }
    hookLog("installTooltipHooks: setHtml=%p setPlain=%p setMarkdown=%p",
            (void*)g_setHtml, (void*)g_setPlain, (void*)g_setMarkdown);
}

// Hook QPainter::drawStaticText（网络编辑器节点标题/名称的静态文本路径）.?
void installStaticTextHooks() {
    HMODULE qtGui = GetModuleHandleW(L"Qt6Gui.dll");
    if (!qtGui)
        return;
    void *f = GetProcAddress(qtGui,
        "?drawStaticText@QPainter@@QEAAXAEBVQPointF@@AEBVQStaticText@@@Z");
    if (f && !g_drawStaticTextPF) {
        g_drawStaticTextPF = reinterpret_cast<DrawStaticTextPF>(f);
        for (HMODULE mod : loadedModules())
            if (mod != g_moduleHandle)
                replaceImportInModule(mod, g_hookSlots, f,
                                      reinterpret_cast<void *>(&hookedDrawStaticText));
    }
    hookLog("installStaticTextHooks: drawStaticText(PF)=%p",
            (void*)g_drawStaticTextPF);
}

#ifdef HAVE_HDK
// ---------------------------------------------------------------------------
// 节点文字诊断（对应八.?Font::CompiledString）：网络编辑器文字走 RE .?// RE_Font::createFontDeferData(strings, fonts, positions, colors, ...) —.?.?// 字符串数组编成文本几何。这.?hook 它，把传入的字符串打印出来，确认节点
// 文字确实从这里进来；确认后再做字符串替换实现翻译.?// .?ABI 等价的通用类型定义函数指针（避免引重头 RE 头），仅依赖 UT 头读字符串.?// ---------------------------------------------------------------------------
using CreateFontDeferDataFn = void (*)(void *, const void *, const void *,
                                       const void *, const void *, const void *,
                                       float, float, float, float, void *, bool);
CreateFontDeferDataFn g_createFontDeferData = nullptr;

// .?HDK SDK 头推导的最小内存布局（避.?include UT/RE 头，那会.?TBB 等重依赖）：
//   UT_StringHolder = { const char* myData; int32 myLength; uint32 myHash; }
//   UT_Array<T>     = { T* myData; LabeledCapacity myCapacity; exint mySize; }
//     其中 LabeledCapacity(=UT_LabeledCapacity) 包裹 uint64 容量.?
struct UtStrHolderView { const char *data; int32_t length; uint32_t hash; };
struct UtStrArrayView  {
    UtStrHolderView *items;   // offset 0  myData
    uint64_t         capacity;// offset 8  myCapacity
    int64_t          size;    // offset 16 mySize
};

void hookedCreateFontDeferData(void *render, const void *stringsRef,
                               const void *a3, const void *a4, const void *a5,
                               const void *a6, float f1, float f2, float f3,
                               float f4, void *out, bool flag) {
    if (g_createFontDeferData) {
        { // 无条件调用诊断：确认该函数是否真的被调用
            static int callCount = 0;
            if (callCount < 6) {
                ++callCount;
                hookLog("FONTDEFER CALL[%d]: render=%p stringsRef=%p", callCount,
                        render, stringsRef);
            } else {
                static bool calledOnce = false;
                if (!calledOnce) {
                    calledOnce = true;
                    hookLog("FONTDEFER CALL: ... (more calls suppressed)");
                }
            }
        }
        if (stringsRef) {
            const UtStrArrayView *arr =
                reinterpret_cast<const UtStrArrayView *>(stringsRef);
            const int64_t n = arr->size;
            for (int64_t i = 0; i < n && i < 40; ++i) {
                const UtStrHolderView &s = arr->items[i];
                if (s.data && s.length > 0)
                    hookLog("FONTDEFER[%d]: '%.*s'", (int)i, (int)s.length, s.data);
            }
            if (n > 40)
                hookLog("FONTDEFER: ... (%lld more)", (long long)(n - 40));
        }
        g_createFontDeferData(render, stringsRef, a3, a4, a5, a6,
                              f1, f2, f3, f4, out, flag);
    }
}

void installFontDeferHook() {
    HMODULE re = GetModuleHandleW(L"libRE.dll");
    if (!re) {
        hookLog("installFontDeferHook: libRE.dll not loaded");
        return;
    }
    void *orig = reinterpret_cast<void *>(GetProcAddress(re,
        "?createFontDeferData@RE_Font@@SAXPEAVRE_Render@@AEBVUT_StringArray@@"
        "AEBV?$UT_Array@PEAVRE_Font@@@@AEBV?$UT_Array@PEAVtransform@UT_Unicode@@@@"
        "AEBV?$UT_Array@U?$UT_RGBAT@M@@@@AEBV?$UT_Array@V?$UT_Vector3T@M@@@@"
        "MMMMAEAV?$UT_Array@VRE_FontDeferData@@@@_N@Z"));
    if (!orig) {
        hookLog("installFontDeferHook: createFontDeferData NOT found");
        return;
    }
    g_createFontDeferData = reinterpret_cast<CreateFontDeferDataFn>(orig);
    const size_t before = g_hookSlots.size();
    for (HMODULE mod : loadedModules()) {
        if (mod == g_moduleHandle)
            continue;
        if (replaceImportInModule(mod, g_hookSlots, orig,
                                  reinterpret_cast<void *>(&hookedCreateFontDeferData)))
            hookLog("installFontDeferHook: patched %S", moduleBaseName(mod).c_str());
    }
    hookLog("installFontDeferHook: orig=%p slots=%zu", orig,
            g_hookSlots.size() - before);
}
#endif

// ---------------------------------------------------------------------------
// 字体测量钩子安装：解.?Qt6 .?QFontMetrics 符号（Qt6 已移.?width）// .?horizontalAdvance 替代），再遍历模块替.?IAT 槽.?// ---------------------------------------------------------------------------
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
    { // 诊断：节点渲染文本命中次数
        static int n = 0;
        if (n < 40)
            hookLog("RVADDTEXT[%d]: '%s'", ++n, text ? text : "");
    }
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

// ---------------------------------------------------------------------------
// 事件过滤器：实时刷新（substance3d 同款思路）.?// 不遍历全.?widget（那会卡死），而是拦截每个控件的显.?准备/布局/重绘
// 事件，对触发的那中widget .?update()，让它重新走 drawText 钩子完成翻译.?// 这样界面每次变化都即时翻译，且分散到单个事件，安全不卡死.?// ---------------------------------------------------------------------------
class RefreshEventFilter final : public QObject {
public:
    using QObject::QObject;
bool eventFilter(QObject *object, QEvent *event) override {
        const QEvent::Type type = event->type();
        if (type == QEvent::FocusIn) {
            if (auto *widget = qobject_cast<QWidget *>(object)) {
                if (widget->metaObject())
                    hookLog("FOCUS-IN: class='%s' waIM=%d type=%d",
                            widget->metaObject()->className(),
                            widget->testAttribute(Qt::WA_InputMethodEnabled) ? 1 : 0,
                            (int)widget->focusPolicy());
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
          if (auto *newWidget = qobject_cast<QWidget *>(object)) {
              if (type == QEvent::Show || type == QEvent::Polish || type == QEvent::ChildAdded) {
                  const QMetaObject *meta = newWidget->metaObject();
                  if (meta) {
                      const QString cls = QString::fromLatin1(meta->className());
                      if (!g_seenWidgetClasses.contains(cls)) {
                          g_seenWidgetClasses.insert(cls, true);
                          hookLog("NEWWIDGET: class='%s' visible=%d",
                                  qPrintable(cls), newWidget->isVisible() ? 1 : 0);
                      }
                  }
              }
          }
          if (qgetenv("HOUDINI_CHINESE_DUMP_UI") == QByteArrayLiteral("1")) {
          if (auto *repaintWidget = qobject_cast<QWidget *>(object)) {
              if (type == QEvent::Show || type == QEvent::Polish)
                  installREPainterPaintEventHook(repaintWidget);
          }
              if (type == QEvent::Show || type == QEvent::Polish || type == QEvent::ChildAdded) {
                  if (auto *widget = qobject_cast<QWidget *>(object)) {
                      const QMetaObject *meta = widget->metaObject();
                      if (meta)
                          hookLog("UIWIDGET: class='%s' name='%s' visible=%d parent='%s'",
                                  meta->className(),
                                  qPrintable(widget->objectName()),
                                  widget->isVisible() ? 1 : 0,
                                  widget->parentWidget() && widget->parentWidget()->metaObject()
                                      ? widget->parentWidget()->metaObject()->className()
                                      : "");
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

// 强制本进程所有顶层可见窗口及其子窗口重绘（Win32 层，不遍.?Qt widget 树，
// 安全）。网络编辑器可能是独立窗.?.?HWND，只重绘主窗口会漏掉它.?
BOOL CALLBACK ForceRepaintWindow(HWND hwnd, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd))
        return TRUE;
    if (GetWindow(hwnd, GW_OWNER))
        return TRUE;
    InvalidateRect(hwnd, nullptr, TRUE);
    RedrawWindow(hwnd, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    InvalidateRect(hwnd, nullptr, TRUE);
    return TRUE;
}

void forceMainWindowRepaint() {
    EnumWindows(ForceRepaintWindow, 0);
}

void dumpWidgetClasses() {
    if (qgetenv("HOUDINI_CHINESE_DUMP_UI") != QByteArrayLiteral("1"))
        return;
    hookLog("DUMP_UI: begin");
    const QWidgetList widgets = QApplication::allWidgets();
    for (QWidget* w : widgets) {
        if (!w) continue;
        const QMetaObject* meta = w->metaObject();
        hookLog("DUMP_UI: class='%s' name='%s' visible=%d window=%d parent='%s'",
                meta ? meta->className() : "?",
                qPrintable(w->objectName()),
                w->isVisible() ? 1 : 0,
                w->isWindow() ? 1 : 0,
                w->parentWidget()
                    ? (w->parentWidget()->metaObject()
                        ? w->parentWidget()->metaObject()->className()
                        : "?")
                    : "");
    }
    hookLog("DUMP_UI: end count=%d", widgets.size());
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
    // 强制主窗口整幅重绘：Houdini 界面注入时已静止，事件过滤器不会立刻.?    // 触发。用 Win32 强制主窗口（含子窗口）重绘，等效于「手动激活窗口」的
    // 重绘路径，让所有已显示文本重新.?drawText 钩子完成翻译，无需用户手动
    // 激活。之后界面变化由事件过滤器接手（新建/布局/显示.?update）.?    // 注意：不要用 topLevelWidgets()/allWidgets() 遍历——在 Houdini 6.8 中    // 即便 ABI 对齐也会卡死，这里改用纯 Win32 层，安全且即效.?    forceMainWindowRepaint();
    hookLog("installRefreshFilter: forced main-window repaint");
}

// ---------------------------------------------------------------------------
// 词典加载（DLL 同目.?translations/*_zh.json）// ---------------------------------------------------------------------------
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
    // Phase 1: QApplication exists and execution is on its GUI thread.
    hookLog("runOnGuiThread: entered");
    const std::wstring path = modulePathW(g_moduleHandle);
    hookLog("runOnGuiThread: modulePath='%S'", path.c_str());
    const std::wstring folder = path.empty()
        ? L"" : path.substr(0, path.find_last_of(L"\\/"));
    // 覆盖率验证阶段：先跳过词典加载，直接.?hook，确.?drawText 是否覆盖.?    // 词典加载.?UI 完全就绪后再恢复.?    hookLog("runOnGuiThread: skipping dictionary load for coverage test");
    hookLog("runOnGuiThread: dictionaries loaded, calling installHooks");
    installHooks();
    hookLog("runOnGuiThread: installHooks returned");
    installQTextLayoutDrawHook();
    hookLog("runOnGuiThread: installQTextLayoutDrawHook returned");
    installStyleItemTextHook();
    hookLog("runOnGuiThread: installStyleItemTextHook returned");
    installFontMeasurementHooks();
    hookLog("runOnGuiThread: installFontMeasurementHooks returned");
    installNodeTextHooks();
    hookLog("runOnGuiThread: installNodeTextHooks returned");
    installTooltipHooks();
    hookLog("runOnGuiThread: installTooltipHooks returned");
    installStaticTextHooks();
    hookLog("runOnGuiThread: installStaticTextHooks returned");
#ifdef HAVE_HDK
    installFontDeferHook();
    hookLog("runOnGuiThread: installFontDeferHook returned");
#endif
    installNodeRenderTextHooks();
    hookLog("runOnGuiThread: installNodeRenderTextHooks returned");
    installReputStringHooks();
    hookLog("runOnGuiThread: installReputStringHooks returned");
    installQtQuickLayoutInputHook();
    hookLog("runOnGuiThread: installQtQuickLayoutInputHook returned");
    installQtQuickTextLayoutHook();
    hookLog("runOnGuiThread: installQtQuickTextLayoutHook returned");
    installQSGTextNodeHooks();
    hookLog("runOnGuiThread: installQSGTextNodeHooks returned");
    installUIStringListHooks();
    hookLog("runOnGuiThread: installUIStringListHooks returned");
    installUIStringArrayHooks();
    hookLog("runOnGuiThread: installUIStringArrayHooks returned");
    installUITextCtorHooks();
    hookLog("runOnGuiThread: installUITextCtorHooks returned");
    installUITextPaintHook();
    hookLog("runOnGuiThread: installUITextPaintHook returned");
    installUITableTextPaintHooks();
    hookLog("runOnGuiThread: installUITableTextPaintHooks returned");
    // Phase 2: keep an event filter for UI objects and layouts created later.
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
            installTooltipHooks();
            installStaticTextHooks();
#ifdef HAVE_HDK
            installFontDeferHook();
#endif
            installNodeRenderTextHooks();
              installQTextLayoutDrawHook();
              installStyleItemTextHook();
              installUIStringListHooks();
              installUIStringArrayHooks();
              installUITextCtorHooks();
              installUITextPaintHook();
              installUITableTextPaintHooks();
              installReputStringHooks();
              installQtQuickLayoutInputHook();
              installQtQuickTextLayoutHook();
              installQSGTextNodeHooks();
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
        hookLog("worker: no QApplication found after 300s (instance=%p)",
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
        hookLog("DllMain: process attach");
        HANDLE h = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
        if (h)
            CloseHandle(h);
    }
    return TRUE;
}
