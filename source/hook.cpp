// Houdini pure display-layer translation engine.
// Source text remains in the host control/model; hooks replace only temporary
// paint and measurement arguments. Runtime capabilities are resolved from the
// Qt and Houdini DLLs already loaded by the host.
#include <QtCore/QCoreApplication>
#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QByteArray>
#include <QtCore/QEvent>
#include <QtCore/QTimer>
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
#include <QtGui/QPalette>
#include <QtGui/QWindow>
#include <QtGui/QMouseEvent>
#include <QtGui/QDesktopServices>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCommonStyle>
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
#include "display_text.h"
#include "hotkey_settings.h"
#include "plugin_config.h"
#include "translation_json.h"
#include "placeholder_templates.h"
#include "runtime_compatibility.h"
#include "translation_lookup_cache.h"
#include "untranslated_capture.h"
#include "utf8_text.h"
#include "detours/detours.h"

#include <UI/UI_Event.h>
#include <SYS/SYS_Version.h>
#include <UT/UT_HDKVersion.h>
#include <UT/UT_StringHolder.h>

#include <cwchar>
#include <cstring>
#include <vector>
#include <algorithm>
#include <atomic>
#include <memory>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <string>

namespace {

// Release builds intentionally perform no file I/O. Keep failure annotations
// at their call sites without evaluating their arguments or producing logs.
#define hookLog(...) ((void)0)

// 英文原文 -> 中文 （精确匹配）
std::unordered_map<std::string, std::string> g_translations;
std::unordered_map<std::string, std::string> g_templateDefinitions;
struct DictionaryEntry final {
    uint64_t hash = 0;
    std::string source;
    std::string translation;
};
std::vector<DictionaryEntry> g_dictionaryEntries;
std::unordered_map<uint64_t, size_t> g_dictionaryIndex;
HoudiniChinesePlaceholders::Catalog g_placeholderTemplates;
thread_local HoudiniChineseLookupCache::DirectMapped<> g_lookupCache;
std::atomic_bool g_enabled{true};
std::atomic_bool g_dictionaryReady{false};
thread_local bool g_inDisplayTranslation = false;
struct DisplayTranslationGuard final {
    const bool previous = g_inDisplayTranslation;
    DisplayTranslationGuard() { g_inDisplayTranslation = true; }
    ~DisplayTranslationGuard() { g_inDisplayTranslation = previous; }
};

uint64_t dictionaryHashBytes(const std::string &text) {
    uint64_t hash = HoudiniChineseUtf8::kFnvOffset;
    for (const unsigned char value : text) {
        hash ^= value;
        hash *= HoudiniChineseUtf8::kFnvPrime;
    }
    return hash;
}

QString findDictionaryExact(const QString &key) {
    const HoudiniChineseUtf8::Stats stats =
        HoudiniChineseUtf8::stats(key, 0, key.size());
    const auto found = g_dictionaryIndex.find(stats.hash);
    if (found == g_dictionaryIndex.end())
        return {};
    for (size_t index = found->second;
         index < g_dictionaryEntries.size() &&
         g_dictionaryEntries[index].hash == stats.hash; ++index) {
        const DictionaryEntry &entry = g_dictionaryEntries[index];
        if (entry.source.size() != stats.length)
            continue;
        if (HoudiniChineseUtf8::equals(
                key, 0, key.size(), entry.source.data(), entry.source.size())) {
            return QString::fromUtf8(
                entry.translation.c_str(),
                static_cast<qsizetype>(entry.translation.size()));
        }
    }
    return {};
}
bool g_hooksInstalled = false;
HMODULE g_moduleHandle = nullptr;

QKeySequence g_toggleShortcut =
    HoudiniChineseConfig::defaultToggleShortcut();
bool g_hotkeyDialogOpen = false;
QPointer<HoudiniChineseHotkeyDialog> g_hotkeyDialog;
QString g_configPath;

void forceMainWindowRepaint();
void refreshLanguageDisplay();
void toggleLanguage();
void openHotkeyDialog();

bool isSupportedGuiHost() {
    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return false;
    const wchar_t *name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return _wcsicmp(name, L"houdini.exe") == 0 ||
           _wcsicmp(name, L"houdinifx.exe") == 0 ||
           _wcsicmp(name, L"houdinicore.exe") == 0;
}

bool isCompatibleRuntime() noexcept {
    if (!HoudiniChineseCompatibility::isSupportedRelease(
            SYS_VERSION_MAJOR_INT, SYS_VERSION_MINOR_INT)) {
        return false;
    }
    if (!GetModuleHandleW(L"Qt6Core.dll") ||
        !HoudiniChineseCompatibility::isQt6Major(QT_VERSION_MAJOR)) {
        return false;
    }
    return HoudiniChineseCompatibility::isMatchingHdkApi(
        HDK_API_VERSION, UTgetHDKAPIVersion());
}

bool loadTranslationsFromJson(const std::wstring &path,
                              bool *hasUsableTranslations = nullptr) {
    if (hasUsableTranslations)
        *hasUsableTranslations = false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
        size.QuadPart > 128LL * 1024 * 1024) {
        CloseHandle(file);
        return false;
    }
    std::string json(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    const bool readOk = ReadFile(file, json.data(), static_cast<DWORD>(json.size()),
                                 &read, nullptr) != FALSE &&
                        read == json.size();
    CloseHandle(file);
    if (!readOk) return false;

    HoudiniChineseJson::DictionaryDocument parsed;
    if (!HoudiniChineseJson::parseDictionaryDocument(json, parsed))
        return false;
    bool usableTranslationFound = false;
    for (auto &entry : parsed.translations) {
        const std::string &key = entry.first;
        std::string &value = entry.second;
        if (!key.empty() && !value.empty()) {
            usableTranslationFound = true;
            g_translations.insert_or_assign(key, std::move(value));
        }
    }
    if (hasUsableTranslations)
        *hasUsableTranslations = parsed.hasTranslations &&
                                 usableTranslationFound;
    for (auto &entry : parsed.templates) {
        const std::string &key = entry.first;
        std::string &value = entry.second;
        if (!key.empty() && !value.empty())
            g_templateDefinitions.insert_or_assign(key, std::move(value));
    }
    return true;
}

bool isEastAsianCodePoint(uint32_t value) noexcept {
    return (value >= 0x1100 && value <= 0x11FF) ||
           (value >= 0x2E80 && value <= 0x303F) ||
           (value >= 0x3040 && value <= 0x30FF) ||
           (value >= 0x3130 && value <= 0x318F) ||
           (value >= 0x31F0 && value <= 0x31FF) ||
           (value >= 0x3400 && value <= 0x4DBF) ||
           (value >= 0x4E00 && value <= 0x9FFF) ||
           (value >= 0xA960 && value <= 0xA97F) ||
           (value >= 0xAC00 && value <= 0xD7AF) ||
           (value >= 0xD7B0 && value <= 0xD7FF) ||
           (value >= 0xF900 && value <= 0xFAFF) ||
           (value >= 0xFF00 && value <= 0xFFEF) ||
           (value >= 0x20000 && value <= 0x323AF) ||
           (value >= 0x2F800 && value <= 0x2FA1F);
}

bool containsEastAsianText(const QString &text) {
    bool found = false;
    HoudiniChineseUtf8::forEachCodePoint(
        text, 0, text.size(), [&found](uint32_t value) {
            found = found || isEastAsianCodePoint(value);
        });
    return found;
}

// Exact lookup with mnemonic (&) and modified-state (*) normalization. The
// caller has already trimmed and classified the text on the hot paint path.
QString lookupTranslationUncached(const QString &trimmed) {
    const QString exact = findDictionaryExact(trimmed);
    if (!exact.isEmpty())
        return exact;
    const HoudiniChineseDisplayText::LookupKey fallback =
        HoudiniChineseDisplayText::normalizedFallbackKey(trimmed);
    if (fallback.modified || fallback.text != trimmed) {
        const QString found = findDictionaryExact(fallback.text);
        if (!found.isEmpty())
            return fallback.modified ? found + QLatin1Char('*') : found;
    }
    const QString templated = g_placeholderTemplates.lookup(fallback.text);
    if (!templated.isEmpty())
        return fallback.modified ? templated + QLatin1Char('*') : templated;
    return {};
}

QString lookupTranslation(const QString &trimmed) {
    return g_lookupCache.lookup(trimmed, [&trimmed] {
        return lookupTranslationUncached(trimmed);
    });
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
    if (g_inDisplayTranslation)
        return {};
    DisplayTranslationGuard guard;
    // These are stable internal identifiers for the two native menu-bar
    // actions. Their visible labels must remain mapped in both language modes,
    // otherwise disabling translation exposes the long identifiers and leaves
    // native layout measurement out of sync with painting.
    const QString menuText = text.trimmed();
    if (menuText == QStringLiteral("HoudiniChineseLanguageMenu"))
        return QStringLiteral("中/英");
    if (menuText == QStringLiteral("HoudiniChineseAuthorLink"))
        return QStringLiteral("Bilibili 神说要凑数汉化");

    if (!g_enabled.load(std::memory_order_acquire))
        return {};
    if (text.isEmpty() || menuText.size() <= 1 ||
        containsEastAsianText(menuText))
        return {};
    if (!g_dictionaryReady.load(std::memory_order_acquire))
        return {};
    const QString translated = lookupTranslation(menuText);
    // In normal release operation an untranslated string is returned unchanged,
    // so editor-stack and focus checks cannot affect the result. Only pay for
    // those checks on translation hits, or when development capture is active.
    if (translated.isEmpty() && !HoudiniChineseCapture::isEnabled())
        return {};
    // UI_Text owns Houdini's editable parameter strings. They are user data,
    // not UI labels, so keep them verbatim in both focused and unfocused states.
    if (!g_allowHoudiniUiText && isHoudiniEditorTextCall())
        return {};
    // This common boundary also covers Houdini's native RE/RV text renderer.
    // Exclude only text belonging to the currently focused editor; unrelated
    // labels must remain translated while the user is typing.
    if (isFocusedEditValue(text))
        return {};
    if (translated.isEmpty())
        HoudiniChineseCapture::submit(menuText);
    return translated.isEmpty()
        ? QString()
        : HoudiniChineseDisplayText::preserveOuterWhitespace(text, translated);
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
    QApplication *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    const bool guiThread = app && QThread::currentThread() == app->thread();
    QWidget *w = guiThread && dev ? dynamic_cast<QWidget *>(dev) : nullptr;
    if (isEditableInputWidget(w))
        return {};
    if (w && g_editingActive.load(std::memory_order_acquire) &&
        w == g_editingWidget)
        return {};   // 画笔设备就是当前焦点输入控件 → 画的必是该输入框内容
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
size_t g_hookSlotCount = 0;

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

bool replaceImportInModule(HMODULE module, size_t &patchedSlotCount,
                           void *original, void *replacement) {
    if (!module || !original || !replacement)
        return false;
    HMODULE heldModule = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(module),
                            &heldModule) ||
        !heldModule) {
        return false;
    }
    struct ModuleReference final {
        HMODULE value;
        ~ModuleReference() {
            if (value)
                FreeLibrary(value);
        }
    } moduleReference{heldModule};

    MODULEINFO moduleInfo{};
    if (!GetModuleInformation(GetCurrentProcess(), module, &moduleInfo,
                              sizeof(moduleInfo)) ||
        moduleInfo.SizeOfImage < sizeof(IMAGE_DOS_HEADER)) {
        return false;
    }
    auto *base = reinterpret_cast<unsigned char *>(module);
    const size_t imageSize = moduleInfo.SizeOfImage;
    const auto rangeIsValid = [imageSize](size_t offset, size_t length) {
        return offset <= imageSize && length <= imageSize - offset;
    };
    auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        !rangeIsValid(static_cast<size_t>(dos->e_lfanew),
                      sizeof(IMAGE_NT_HEADERS))) {
        return false;
    }
    auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.NumberOfRvaAndSizes <=
            IMAGE_DIRECTORY_ENTRY_IMPORT)
        return false;
    const IMAGE_DATA_DIRECTORY importDirectory = nt->OptionalHeader
        .DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    const size_t importRva = importDirectory.VirtualAddress;
    if (!importRva ||
        !rangeIsValid(importRva, sizeof(IMAGE_IMPORT_DESCRIPTOR))) {
        return false;
    }
    bool replaced = false;
    auto *descriptors = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(
        base + importRva);
    const size_t availableDescriptors =
        (std::min)(static_cast<size_t>(importDirectory.Size),
                   imageSize - importRva) / sizeof(IMAGE_IMPORT_DESCRIPTOR);
    for (size_t descriptorIndex = 0;
         descriptorIndex < availableDescriptors; ++descriptorIndex) {
        const IMAGE_IMPORT_DESCRIPTOR &descriptor =
            descriptors[descriptorIndex];
        if (!descriptor.Name)
            break;
        const size_t thunkRva = descriptor.FirstThunk;
        if (!thunkRva || !rangeIsValid(thunkRva, sizeof(IMAGE_THUNK_DATA)))
            continue;
        auto *thunks = reinterpret_cast<IMAGE_THUNK_DATA *>(base + thunkRva);
        const size_t availableThunks =
            (imageSize - thunkRva) / sizeof(IMAGE_THUNK_DATA);
        for (size_t thunkIndex = 0; thunkIndex < availableThunks;
             ++thunkIndex) {
            IMAGE_THUNK_DATA *thunk = &thunks[thunkIndex];
            if (!thunk->u1.Function)
                break;
            auto **slot = reinterpret_cast<void **>(&thunk->u1.Function);
            if (*slot != original)
                continue;
            DWORD oldProtection = 0;
            if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE,
                                &oldProtection)) {
                continue;
            }
            void *observed = InterlockedCompareExchangePointer(
                reinterpret_cast<PVOID volatile *>(slot), replacement,
                original);
            DWORD ignored = 0;
            VirtualProtect(slot, sizeof(void *), oldProtection, &ignored);
            if (observed != original)
                continue;
            FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void *));
            ++patchedSlotCount;
            replaced = true;
        }
    }
    return replaced;
}

// ---------------------------------------------------------------------------
// 安装 drawText 钩子（Qt6：GetModuleHandleW(L"Qt6Gui.dll")）
// ---------------------------------------------------------------------------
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
    const std::vector<HMODULE> modules = loadedModules();
    auto hookOne = [&](const char *sym, void *hookFn) -> void * {
        void *orig = reinterpret_cast<void *>(GetProcAddress(qtGui, sym));
        if (!orig) {
            hookLog("installHooks: SYMBOL NOT FOUND: %s", sym);
            return nullptr;
        }
        bool ok = false;
        for (HMODULE module : modules) {
            if (module != g_moduleHandle &&
                replaceImportInModule(module, g_hookSlotCount, orig, hookFn))
                ok = true;
        }
        installed = installed || ok;
        hookLog("installHooks: symbol=%s orig=%p slots=%zu ok=%d",
                sym, orig, g_hookSlotCount, ok ? 1 : 0);
        return orig;
    };
    g_drawPoint = reinterpret_cast<DrawPoint>(hookOne(
        "?drawText@QPainter@@QEAAXAEBVQPoint@@AEBVQString@@@Z",
        reinterpret_cast<void *>(&hookedDrawPoint)));
    g_drawPointF = reinterpret_cast<DrawPointF>(hookOne(
        "?drawText@QPainter@@QEAAXAEBVQPointF@@AEBVQString@@@Z",
        reinterpret_cast<void *>(&hookedDrawPointF)));
    g_drawPointF2 = reinterpret_cast<DrawPointF2>(hookOne(
        "?drawText@QPainter@@QEAAXAEBVQPointF@@AEBVQString@@HH@Z",
        reinterpret_cast<void *>(&hookedDrawPointF2)));
    g_drawRect = reinterpret_cast<DrawRect>(hookOne(
        "?drawText@QPainter@@QEAAXAEBVQRect@@HAEBVQString@@PEAV2@@Z",
        reinterpret_cast<void *>(&hookedDrawRect)));
    g_drawRectFOption = reinterpret_cast<DrawRectFOption>(hookOne(
        "?drawText@QPainter@@QEAAXAEBVQRectF@@AEBVQString@@AEBVQTextOption@@@Z",
        reinterpret_cast<void *>(&hookedDrawRectFOption)));
    g_drawRectFAlign = reinterpret_cast<DrawRectFAlign>(hookOne(
        "?drawText@QPainter@@QEAAXAEBVQRectF@@HAEBVQString@@PEAV2@@Z",
        reinterpret_cast<void *>(&hookedDrawRectFAlign)));
    g_drawXY = reinterpret_cast<DrawXY>(hookOne(
        "?drawText@QPainter@@QEAAXHHAEBVQString@@@Z",
        reinterpret_cast<void *>(&hookedDrawXY)));
    g_drawXYWH = reinterpret_cast<DrawXYWH>(hookOne(
        "?drawText@QPainter@@QEAAXHHHHHAEBVQString@@PEAVQRect@@@Z",
        reinterpret_cast<void *>(&hookedDrawXYWH)));
    if (!installed)
        return false;
    g_hooksInstalled = true;
    hookLog("HOOKS INSTALLED: %zu slots patched", g_hookSlotCount);
    return true;
}

// QTextLayout::draw is resolved once. Late importers are handled by the shared
// bounded module scanner below.
bool installQTextLayoutDrawHook() {
    if (g_qtextLayoutDraw)
        return true;
    HMODULE qtGui = GetModuleHandleW(L"Qt6Gui.dll");
    if (!qtGui)
        return false;
    g_qtextLayoutDraw = reinterpret_cast<QTextLayoutDrawFn>(GetProcAddress(
        qtGui,
        "?draw@QTextLayout@@QEBAXPEAVQPainter@@AEBVQPointF@@AEBV?$QList@UFormatRange@QTextLayout@@@@AEBVQRectF@@@Z"));
    if (!g_qtextLayoutDraw)
        return false;
    for (HMODULE mod : loadedModules()) {
        if (mod == g_moduleHandle)
            continue;
        replaceImportInModule(mod, g_hookSlotCount,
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

    void *expected = *slot;
    g_styleDrawItemTextVtableOriginal =
        reinterpret_cast<StyleDrawItemText>(expected);
    DWORD oldProtection = 0;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &oldProtection))
        return false;
    void *observed = InterlockedCompareExchangePointer(
        reinterpret_cast<PVOID volatile *>(slot),
        reinterpret_cast<void *>(&hookedStyleDrawItemText), expected);
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(void *), oldProtection, &ignored);
    if (observed != expected)
        return observed ==
            reinterpret_cast<void *>(&hookedStyleDrawItemText);
    FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void *));
    ++g_hookSlotCount;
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
bool attachNativeLifecycleHook(Function &original, Function replacement) {
    // This DLL's worker starts after the loader lock is released, but Houdini
    // can already have several active threads before QApplication exists.
    // Always enlist every process thread so early menu-constructor hooks are
    // installed with the same safety guarantees as later hooks.
    return attachInlineHook(original, replacement);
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

enum class NativeMenuAction : unsigned char {
    None,
    ToggleLanguage,
    OpenHotkeyDialog,
    OpenAuthorLink,
};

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
    // Houdini may not emit endLocate when a modal dialog is opened from the
    // private menu bar. Never let that stale hover state reinterpret clicks in
    // the dialog as additional menu-bar gestures.
    g_languageMenuHovered.store(false, std::memory_order_release);
    g_authorMenuHovered.store(false, std::memory_order_release);
    // Set the guard before constructing/showing the editor. This guarantees
    // that the key release completing a newly recorded shortcut cannot also
    // reach the global language-toggle handler.
    g_hotkeyDialogOpen = true;
    auto *dialog = new HoudiniChineseHotkeyDialog(
        QApplication::activeWindow(), g_toggleShortcut, g_configPath);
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

void queueNativeMenuAction(NativeMenuAction action) {
    auto *app = QCoreApplication::instance();
    if (!app || action == NativeMenuAction::None)
        return;
    QTimer::singleShot(0, app, [action] {
        switch (action) {
        case NativeMenuAction::ToggleLanguage:
            toggleLanguage();
            break;
        case NativeMenuAction::OpenHotkeyDialog:
            openHotkeyDialog();
            break;
        case NativeMenuAction::OpenAuthorLink:
            QDesktopServices::openUrl(QUrl(QStringLiteral(
                "https://space.bilibili.com/281243426")));
            break;
        case NativeMenuAction::None:
            break;
        }
    });
}

bool handleNativeMenuAction(void *self, void *event) {
    if (self == g_languageMenuBarItem.load(std::memory_order_acquire)) {
        // Do not broadcast Houdini UI events while libUI is still dispatching
        // beginSelect(). Run both actions after the native event unwinds.
        queueNativeMenuAction(isRightButtonEvent(event)
            ? NativeMenuAction::OpenHotkeyDialog
            : NativeMenuAction::ToggleLanguage);
        return true;
    }
    if (self == g_authorMenuBarItem.load(std::memory_order_acquire)) {
        if (!isRightButtonEvent(event))
            queueNativeMenuAction(NativeMenuAction::OpenAuthorLink);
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
        // A stale private-menu hover can survive while a modal window owns the
        // mouse. Clear any half-finished menu gesture and let the dialog receive
        // its own button presses unchanged.
        if (g_hotkeyDialogOpen || QApplication::activeModalWidget()) {
            armedAction_ = NativeMenuAction::None;
            return false;
        }
        if (nativeMessage->message == WM_SETCURSOR &&
            g_authorMenuHovered.load(std::memory_order_acquire)) {
            SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32649)));
            if (result)
                *result = TRUE;
            return true;
        }

        // UI_MenuBarItem is a private Houdini control. Some startup/event
        // paths do not call beginSelect() for an empty top-level submenu, so
        // handle pointer gestures at the Win32 boundary as a reliable fallback.
        // Arm on press and activate on release only if the pointer is still on
        // the same sentinel item; consuming both messages also prevents an
        // empty fly-out menu from opening.
        if (nativeMessage->message == WM_LBUTTONDOWN) {
            if (g_languageMenuHovered.load(std::memory_order_acquire))
                armedAction_ = NativeMenuAction::ToggleLanguage;
            else if (g_authorMenuHovered.load(std::memory_order_acquire))
                armedAction_ = NativeMenuAction::OpenAuthorLink;
            else
                return false;
            if (result)
                *result = 0;
            return true;
        }
        if (nativeMessage->message == WM_RBUTTONDOWN) {
            if (!g_languageMenuHovered.load(std::memory_order_acquire))
                return false;
            armedAction_ = NativeMenuAction::OpenHotkeyDialog;
            if (result)
                *result = 0;
            return true;
        }
        const bool leftRelease = nativeMessage->message == WM_LBUTTONUP;
        const bool rightRelease = nativeMessage->message == WM_RBUTTONUP;
        if ((leftRelease || rightRelease) &&
            armedAction_ != NativeMenuAction::None) {
            const NativeMenuAction action = armedAction_;
            armedAction_ = NativeMenuAction::None;
            const bool matchingButton =
                (rightRelease &&
                 action == NativeMenuAction::OpenHotkeyDialog) ||
                (leftRelease &&
                 action != NativeMenuAction::OpenHotkeyDialog);
            const bool stillHovered =
                ((action == NativeMenuAction::ToggleLanguage ||
                  action == NativeMenuAction::OpenHotkeyDialog) &&
                 g_languageMenuHovered.load(std::memory_order_acquire)) ||
                (action == NativeMenuAction::OpenAuthorLink &&
                 g_authorMenuHovered.load(std::memory_order_acquire));
            if (matchingButton && stillHovered)
                queueNativeMenuAction(action);
            if (result)
                *result = 0;
            return true;
        }
        if (nativeMessage->message == WM_CANCELMODE ||
            nativeMessage->message == WM_CAPTURECHANGED)
            armedAction_ = NativeMenuAction::None;
        return false;
    }

private:
    NativeMenuAction armedAction_ = NativeMenuAction::None;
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
    const bool unsafeFormats = layout && (formats.size() > 1 ||
        (formats.size() == 1 &&
         (formats.constFirst().start != 0 ||
          formats.constFirst().length < layout->text().size())));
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
        void *observed = InterlockedCompareExchangePointer(
            reinterpret_cast<PVOID volatile *>(&vtable[i]), hook, paint);
        DWORD ignored = 0;
        VirtualProtect(&vtable[i], sizeof(void *), oldProtection, &ignored);
        if (observed != paint)
            return observed == hook;
        FlushInstructionCache(GetCurrentProcess(), &vtable[i], sizeof(void *));
        ++g_hookSlotCount;
        return true;
    }
    return false;
}

bool installUITextPaintHook() {
    HMODULE ui = GetModuleHandleW(L"libUI.dll");
    if (!ui)
        return false;
    if (!g_uiTextPaint) {
        void *paint = reinterpret_cast<void *>(GetProcAddress(ui,
            "?paint@UI_Text@@UEAAXAEAVQStylePainter@@AEBVQRect@@PEAX@Z"));
        if (!paint) {
            hookLog("UITextPaintHook: paint symbol missing");
            return false;
        }
        g_uiTextPaint = reinterpret_cast<UITextPaintFn>(paint);

        // SI_Tree calls UI_Text::paint directly through libSI.dll's import
        // table. The bounded module scan handles later importers.
        const std::vector<HMODULE> modules = loadedModules();
        for (HMODULE mod : modules) {
            if (mod != g_moduleHandle)
                replaceImportInModule(
                    mod, g_hookSlotCount, paint,
                    reinterpret_cast<void *>(&hookedUITextPaint));
        }
    }
    return patchUITextPaintVtable(
        ui, "??_7UI_Text@@6B@",
        "?paint@UI_Text@@UEAAXAEAVQStylePainter@@AEBVQRect@@PEAX@Z",
        reinterpret_cast<void *>(&hookedUITextPaint), g_uiTextPaint);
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

// Patch QGraphics text paint imports. The bounded rescan catches node editor
// modules that Houdini loads only after a project opens.
bool g_nodeTextSymbolsResolved = false;
bool installNodeTextHooks() {
    if (g_nodeTextSymbolsResolved)
        return true;
    HMODULE qtWidgets = GetModuleHandleW(L"Qt6Widgets.dll");
    if (!qtWidgets)
        return false;
    const std::vector<HMODULE> modules = loadedModules();
    void *origSimple = reinterpret_cast<void *>(GetProcAddress(qtWidgets,
        "?paint@QGraphicsSimpleTextItem@@UEAAXPEAVQPainter@@PEBVQStyleOptionGraphicsItem@@PEAVQWidget@@@Z"));
    if (origSimple) {
        g_graphicsSimpleTextPaint = reinterpret_cast<GraphicsSimpleTextPaint>(origSimple);
        for (HMODULE mod : modules) {
            if (mod == g_moduleHandle)
                continue;
            replaceImportInModule(
                mod, g_hookSlotCount, origSimple,
                reinterpret_cast<void *>(&hookedGraphicsSimpleTextPaint));
        }
    }
    void *origText = reinterpret_cast<void *>(GetProcAddress(qtWidgets,
        "?paint@QGraphicsTextItem@@UEAAXPEAVQPainter@@PEBVQStyleOptionGraphicsItem@@PEAVQWidget@@@Z"));
    if (origText) {
        g_graphicsTextPaint = reinterpret_cast<GraphicsTextPaint>(origText);
        for (HMODULE mod : modules) {
            if (mod == g_moduleHandle)
                continue;
            replaceImportInModule(
                mod, g_hookSlotCount, origText,
                reinterpret_cast<void *>(&hookedGraphicsTextPaint));
        }
    }
    g_nodeTextSymbolsResolved = true;
    return g_graphicsSimpleTextPaint || g_graphicsTextPaint;
}

// Hook QPainter::drawStaticText for network editor titles and names.
void installStaticTextHooks() {
    if (g_drawStaticTextPF)
        return;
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
                mod, g_hookSlotCount,
                reinterpret_cast<void *>(g_drawStaticTextPF),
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
    if (t.isEmpty())
        return {};
    const QByteArray utf8 = t.toUtf8();
    return std::string(utf8.constData(), static_cast<size_t>(utf8.size()));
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
bool g_nodeRenderSymbolsResolved = false;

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
    if (g_nodeRenderSymbolsResolved)
        return;
    HMODULE rv = GetModuleHandleW(L"libRV.dll");
    if (!rv) {
        hookLog("installNodeRenderTextHooks: libRV.dll not loaded");
        return;
    }
    g_nodeRenderSymbolsResolved = true;
    const std::vector<HMODULE> modules = loadedModules();
    const auto patchTarget = [&modules](void *original, void *replacement) {
        bool patched = false;
        for (HMODULE module : modules) {
            if (module != g_moduleHandle &&
                replaceImportInModule(
                    module, g_hookSlotCount, original, replacement))
                patched = true;
        }
        return patched;
    };
    void *add = reinterpret_cast<void *>(GetProcAddress(rv,
        "?addText@RV_TextRender@@QEAAXPEBDAEAVRE_Font@@MMMAEBVUT_Color@@M@Z"));
    if (add) {
        g_rvAddText = reinterpret_cast<RVAddTextFn>(add);
        if (patchTarget(add, reinterpret_cast<void *>(&hookedRVAddText)))
            hookLog("installNodeRenderTextHooks: addText IAT patched");
    }
    void *add2 = reinterpret_cast<void *>(GetProcAddress(rv,
        "?addText@RV_TextRender@@QEAAXPEBDAEAVRE_Font@@MMAEBVUT_Color@@M@Z"));
    if (add2) {
        g_rvAddText2 = reinterpret_cast<RVAddText2Fn>(add2);
        if (patchTarget(add2, reinterpret_cast<void *>(&hookedRVAddText2)))
            hookLog("installNodeRenderTextHooks: addText2 IAT patched");
    }
    void *rnd = reinterpret_cast<void *>(GetProcAddress(rv,
        "?renderText@RV_TextRender@@SAXPEAVRV_Render@@AEAVRE_Font@@PEBDMMMAEBVUT_Color@@MAEBV?$UT_Rect@VUT_DimRectImpl@@@@@Z"));
    if (rnd) {
        g_rvRender = reinterpret_cast<RVRenderFn>(rnd);
        if (patchTarget(rnd, reinterpret_cast<void *>(&hookedRVRender)))
            hookLog("installNodeRenderTextHooks: renderText IAT patched");
    }
    hookLog("installNodeRenderTextHooks: addText=%p addText2=%p render=%p",
            (void *)g_rvAddText, (void *)g_rvAddText2, (void *)g_rvRender);
}

size_t g_fontHookSlotCount = 0;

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
        if (!isExecutableAddress(p))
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
    const std::vector<HMODULE> modules = loadedModules();
    for (HMODULE module : modules) {
        if (module == g_moduleHandle)
            continue;
        for (const Sym &s : syms) {
            if (s.orig)
                replaceImportInModule(
                    module, g_fontHookSlotCount, s.orig, s.hook);
        }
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
        hookLog("FONT HOOKS INSTALLED: measure ready(slots=%zu)",
                g_fontHookSlotCount);
    } else {
        hookLog("FONT HOOKS: symbols invalid, measurement disabled");
    }
}

std::unordered_set<HMODULE> g_scannedImportModules;

void patchKnownImportsInModule(HMODULE module) {
    if (!module || module == g_moduleHandle)
        return;
    const auto patch = [module](size_t &patchedSlotCount,
                                void *original, void *replacement) {
        if (original)
            replaceImportInModule(
                module, patchedSlotCount, original, replacement);
    };

    patch(g_hookSlotCount, reinterpret_cast<void *>(g_drawPoint),
          reinterpret_cast<void *>(&hookedDrawPoint));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_drawPointF),
          reinterpret_cast<void *>(&hookedDrawPointF));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_drawPointF2),
          reinterpret_cast<void *>(&hookedDrawPointF2));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_drawRect),
          reinterpret_cast<void *>(&hookedDrawRect));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_drawRectFOption),
          reinterpret_cast<void *>(&hookedDrawRectFOption));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_drawRectFAlign),
          reinterpret_cast<void *>(&hookedDrawRectFAlign));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_drawXY),
          reinterpret_cast<void *>(&hookedDrawXY));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_drawXYWH),
          reinterpret_cast<void *>(&hookedDrawXYWH));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_qtextLayoutDraw),
          reinterpret_cast<void *>(&hookedQTextLayoutDraw));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_graphicsSimpleTextPaint),
          reinterpret_cast<void *>(&hookedGraphicsSimpleTextPaint));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_graphicsTextPaint),
          reinterpret_cast<void *>(&hookedGraphicsTextPaint));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_drawStaticTextPF),
          reinterpret_cast<void *>(&hookedDrawStaticText));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_rvAddText),
          reinterpret_cast<void *>(&hookedRVAddText));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_rvAddText2),
          reinterpret_cast<void *>(&hookedRVAddText2));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_rvRender),
          reinterpret_cast<void *>(&hookedRVRender));
    patch(g_hookSlotCount, reinterpret_cast<void *>(g_uiTextPaint),
          reinterpret_cast<void *>(&hookedUITextPaint));

    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmHAdv),
          reinterpret_cast<void *>(&hookedFontHAdv));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmBRect),
          reinterpret_cast<void *>(&hookedFontBRect));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmBRectRect),
          reinterpret_cast<void *>(&hookedFontBRectRect));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmBRectXYWH),
          reinterpret_cast<void *>(&hookedFontBRectXYWH));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmSize),
          reinterpret_cast<void *>(&hookedFontSize));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmTBRect),
          reinterpret_cast<void *>(&hookedFontTBRect));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmElide),
          reinterpret_cast<void *>(&hookedFontElide));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmfHAdv),
          reinterpret_cast<void *>(&hookedFontFHAdv));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmfBRect),
          reinterpret_cast<void *>(&hookedFontFBRect));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmfBRectRect),
          reinterpret_cast<void *>(&hookedFontFBRectRect));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmfSize),
          reinterpret_cast<void *>(&hookedFontFSize));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmfTBRect),
          reinterpret_cast<void *>(&hookedFontFTBRect));
    patch(g_fontHookSlotCount, reinterpret_cast<void *>(g_fmfElide),
          reinterpret_cast<void *>(&hookedFontFElide));
}

void rememberCurrentImportModules() {
    for (HMODULE module : loadedModules())
        g_scannedImportModules.insert(module);
}

void patchNewImportModules() {
    const std::vector<HMODULE> modules = loadedModules();
    const std::unordered_set<HMODULE> current(modules.begin(), modules.end());
    for (auto iterator = g_scannedImportModules.begin();
         iterator != g_scannedImportModules.end();) {
        if (current.find(*iterator) == current.end())
            iterator = g_scannedImportModules.erase(iterator);
        else
            ++iterator;
    }
    for (HMODULE module : modules) {
        if (g_scannedImportModules.insert(module).second)
            patchKnownImportsInModule(module);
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
        if (!g_hotkeyDialogOpen && !QApplication::activeModalWidget() &&
            (type == QEvent::MouseButtonPress ||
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
        if (type == QEvent::KeyPress) {
            const auto *key = static_cast<QKeyEvent *>(event);
            const bool shortcutInputBlocked = g_hotkeyDialogOpen ||
                QApplication::activeModalWidget();
            if (HoudiniChineseConfig::shouldActivateShortcut(
                    g_toggleShortcut, key->keyCombination(),
                    key->isAutoRepeat(), shortcutInputBlocked)) {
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
        } else if (type == QEvent::Destroy &&
                   g_editingWidget.data() == object) {
            // A private Houdini editor is not guaranteed to emit FocusOut
            // before destruction. Do not leave the render-thread fast guard
            // permanently active after its QPointer has been cleared.
            g_editingActive.store(false, std::memory_order_release);
            g_editingWidget = nullptr;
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
        if (n < buf.size())
            return std::wstring(buf.data(), n);
        if (buf.size() == 32768)
            break;
        buf.resize(buf.size() * 2);
    }
    return L"";
}

void loadDictionariesFromDir(const std::wstring &dir) {
    g_dictionaryReady.store(false, std::memory_order_release);
    g_translations.clear();
    g_templateDefinitions.clear();
    g_placeholderTemplates.clear();
    const std::wstring translationsDir = dir + L"\\translations";
    WIN32_FIND_DATAW data{};
    HANDLE search = FindFirstFileW(
        (translationsDir + L"\\*_zh.json").c_str(), &data);
    std::vector<std::wstring> names;
    if (search != INVALID_HANDLE_VALUE) {
        do {
            if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                names.emplace_back(data.cFileName);
        } while (FindNextFileW(search, &data));
        FindClose(search);
    }
    const auto priority = [](const std::wstring &name) {
        if (_wcsicmp(name.c_str(), L"dictionary_rough_zh.json") == 0)
            return 0;
        if (_wcsicmp(name.c_str(), L"dictionary_zh.json") == 0)
            return 2;
        return 1;
    };
    std::sort(names.begin(), names.end(),
              [&priority](const std::wstring &left,
                          const std::wstring &right) {
                  const int leftPriority = priority(left);
                  const int rightPriority = priority(right);
                  if (leftPriority != rightPriority)
                      return leftPriority < rightPriority;
                  return _wcsicmp(left.c_str(), right.c_str()) < 0;
              });
    bool formalDictionaryLoaded = false;
    for (const std::wstring &name : names) {
        bool hasUsableTranslations = false;
        const bool loaded = loadTranslationsFromJson(
            translationsDir + L"\\" + name, &hasUsableTranslations);
        if (_wcsicmp(name.c_str(), L"dictionary_zh.json") == 0)
            formalDictionaryLoaded = loaded && hasUsableTranslations;
    }
    // Never promote the rough development dictionary to the sole runtime
    // source when the formal dictionary is missing or malformed.
    if (!formalDictionaryLoaded) {
        g_translations.clear();
        g_templateDefinitions.clear();
    }
    g_dictionaryEntries.clear();
    g_dictionaryEntries.reserve(g_translations.size());
    for (auto &entry : g_translations) {
        g_dictionaryEntries.push_back({
            dictionaryHashBytes(entry.first), entry.first,
            std::move(entry.second)});
    }
    std::sort(g_dictionaryEntries.begin(), g_dictionaryEntries.end(),
              [](const DictionaryEntry &left, const DictionaryEntry &right) {
                  if (left.hash != right.hash)
                      return left.hash < right.hash;
                  return left.source < right.source;
              });
    g_dictionaryIndex.clear();
    g_dictionaryIndex.reserve(g_dictionaryEntries.size());
    for (size_t index = 0; index < g_dictionaryEntries.size(); ++index)
        g_dictionaryIndex.emplace(g_dictionaryEntries[index].hash, index);
    for (const auto &entry : g_templateDefinitions) {
        QString error;
        const bool accepted = g_placeholderTemplates.addOrAssignDeferred(
            QString::fromUtf8(entry.first.data(),
                              static_cast<qsizetype>(entry.first.size())),
            QString::fromUtf8(entry.second.data(),
                              static_cast<qsizetype>(entry.second.size())),
            &error);
        if (!accepted)
            hookLog("invalid placeholder template ignored");
    }
    g_placeholderTemplates.finalize();
    g_templateDefinitions.clear();
    g_translations.clear();
    g_dictionaryReady.store(formalDictionaryLoaded,
                            std::memory_order_release);
}

void runOnGuiThread(QApplication *app) {
    const std::wstring path = modulePathW(g_moduleHandle);
    const std::wstring folder = path.empty()
        ? L"" : path.substr(0, path.find_last_of(L"\\/"));
    const QString pluginDirectory = folder.empty()
        ? QString() : QString::fromStdWString(folder);
    g_configPath = HoudiniChineseConfig::path(pluginDirectory);
    const HoudiniChineseConfig::Values config =
        HoudiniChineseConfig::load(g_configPath);
    HoudiniChineseCapture::initialize(
        pluginDirectory, app, config.captureEnabled);
    g_toggleShortcut = config.toggleShortcut;

    // Retry the private menu hooks after QApplication exists. A Detours
    // transaction can race Houdini worker-thread creation during startup.
    installNativeMenuActionHooks();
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
    rememberCurrentImportModules();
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
            installNativeMenuActionHooks();
            installHooks();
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
            patchNewImportModules();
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

DWORD workerMain() {
    hookLog("worker: starting, waiting for QApplication");
    // A plug-in linked to one HDK must never patch a process with a different
    // ABI. Package release filtering handles normal installs; this exact check
    // also covers ABI-breaking daily builds inside the same X.Y release.
    if (!isCompatibleRuntime())
        return 1;
    // Hooks remain installed for the process lifetime. Pin this DLL so a host
    // DSO refresh cannot unload their code while patched call sites still
    // reference it.
    HMODULE pinnedModule = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(g_moduleHandle),
                           &pinnedModule) ||
        !pinnedModule) {
        return 1;
    }
    // Capture the two native menu item constructors before dictionary parsing.
    // Parsing a large dictionary can overlap Houdini's menu construction; if
    // the constructor hooks are installed afterwards, both sentinels remain
    // visible but their object pointers are never recorded and cannot click.
    installNativeMenuActionHooks();

    // Publish the immutable dictionary before any display hook can run.
    const std::wstring modulePath = modulePathW(g_moduleHandle);
    const std::wstring moduleFolder = modulePath.empty()
        ? L"" : modulePath.substr(0, modulePath.find_last_of(L"\\/"));
    if (!moduleFolder.empty())
        loadDictionariesFromDir(moduleFolder);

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

DWORD WINAPI worker(LPVOID) noexcept {
    try {
        return workerMain();
    } catch (...) {
        // No C++ exception may escape a Win32 thread entry point inside the
        // host process. A failed startup leaves Houdini running in English.
        return 1;
    }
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
