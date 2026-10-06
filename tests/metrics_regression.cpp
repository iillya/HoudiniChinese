// Run the production adapters and Qt6Widgets import installation without
// loading a plug-in into Houdini or modifying a control's source text.
#include "../source/hook.cpp"

#include <QtWidgets/QMenuBar>
#include <QtWidgets/QVBoxLayout>
#include <QtGui/QPicture>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtCore/QElapsedTimer>

#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

// Real MSVC RTTI with the host base identities, without calling its private ABI.
class UI_Text { public: virtual ~UI_Text() = default; };
class PreferredLabelFixture : public UI_Text {};
class UI_InputFieldLook { public: virtual ~UI_InputFieldLook() = default; };
class PreferredInputFixture : public UI_InputFieldLook {};

namespace {

const QString sourceText = QStringLiteral("File");
const QString displayText = QStringLiteral("文件与项目设置");

QString legacyObservedText;
int legacyObservedStyle = 0;
QPointF legacyObservedPosition;
std::array<QColor, 5> legacyObservedColors;
std::array<int, 4> legacyObservedSelection;

void legacyLayoutProbe(void *, const QPointF &position, QTextLayout *layout,
    const QColor &color, int style, const QColor &styleColor, const QColor &anchorColor,
    const QColor &selectionColor, const QColor &selectedTextColor,
    int selectionStart, int selectionEnd, int lineStart, int lineCount) {
    legacyObservedText = layout->text();
    legacyObservedStyle = style;
    legacyObservedPosition = position;
    legacyObservedColors = {color, styleColor, anchorColor, selectionColor, selectedTextColor};
    legacyObservedSelection = {selectionStart, selectionEnd, lineStart, lineCount};
}

void legacyDocumentProbe(void *, const QPointF &position, QTextDocument *document,
    const QColor &color, int style, const QColor &styleColor, const QColor &anchorColor,
    const QColor &selectionColor, const QColor &selectedTextColor, int selectionStart, int selectionEnd) {
    legacyObservedText = document->toPlainText();
    legacyObservedStyle = style;
    legacyObservedPosition = position;
    legacyObservedColors = {color, styleColor, anchorColor, selectionColor, selectedTextColor};
    legacyObservedSelection = {selectionStart, selectionEnd, 0, -1};
}

void verifyLegacyQuickAdapters() {
    const QPointF position(13.5, 27.25);
    const std::array<QColor, 5> colors = {Qt::red, Qt::green, Qt::blue, Qt::yellow, Qt::cyan};
    QTextLayout layout(sourceText);
    layout.beginLayout();
    layout.createLine().setLineWidth(1000);
    layout.endLayout();
    QTextDocument document(sourceText);
    g_legacyQuickLayout = legacyLayoutProbe;
    g_legacyQuickDocument = legacyDocumentProbe;
    g_enabled.store(true);
    const auto invoke = [&](int selectionStart) {
        hookedLegacyQuickLayout(nullptr, position, &layout, colors[0], 3,
            colors[1], colors[2], colors[3], colors[4], selectionStart, -1, 0, -1);
        assert(legacyObservedPosition == position && legacyObservedColors == colors);
        assert(legacyObservedStyle == 3 && legacyObservedSelection[0] == selectionStart);
        assert(legacyObservedSelection[1] == -1 && legacyObservedSelection[2] == 0 &&
               legacyObservedSelection[3] == -1);
    };
    {
        ScopedQuickDisplayText owner;
        invoke(-1);
        assert(legacyObservedText == displayText && layout.text() == sourceText);
        invoke(1);
        assert(legacyObservedText == sourceText);
        hookedLegacyQuickDocument(nullptr, position, &document, colors[0], 2,
            colors[1], colors[2], colors[3], colors[4], -1, -1);
        assert(legacyObservedText == displayText && document.toPlainText() == sourceText);
        assert(legacyObservedPosition == position && legacyObservedColors == colors && legacyObservedStyle == 2);
        {
            TextScope input(TextRole::UserValue);
            invoke(-1);
            assert(legacyObservedText == sourceText);
        }
        g_enabled.store(false);
        invoke(-1);
        assert(legacyObservedText == sourceText);
    }
    g_enabled.store(true);
    invoke(-1);
    assert(legacyObservedText == sourceText);
    g_legacyQuickLayout = nullptr;
    g_legacyQuickDocument = nullptr;
    std::cout << "PASS: Qt 6.5 legacy Quick layout/document ABI, colors, selection, input and English restore\n";
}

void prepareDictionary() {
    const std::pair<const char *, const char *> entries[] = {
        {"File", "文件与项目设置"}, {"Edit", "编辑选项"},
        {"Rough Glass", "粗糙玻璃"},
        {"Render Test Scenes", "渲染测试场景"},
        {"Performance Monitor", "性能监视器"},
        {"Open Template", "打开模板"},
        {"UV Connectivity", "UV 连通性"},
        {"Edge Cut Connectivity", "切边连通性"},
    };
    for (const auto &entry : entries)
        g_dictionaryEntries.push_back(
            {dictionaryHashBytes(entry.first), entry.first, entry.second});
    std::sort(g_dictionaryEntries.begin(), g_dictionaryEntries.end(),
              [](const DictionaryEntry &a, const DictionaryEntry &b) {
                  return a.hash < b.hash;
              });
    for (std::size_t i = 0; i < g_dictionaryEntries.size(); ++i)
        g_dictionaryIndex.emplace(g_dictionaryEntries[i].hash, i);
    g_matching.add(QStringLiteral("File"), displayText);
    g_matching.add(QStringLiteral("Rough Glass"), QStringLiteral("粗糙玻璃"));
    g_matching.finalize();
    g_dictionaryReady.store(true);
}

void verifyTemplateOnlyDictionary() {
    QTemporaryDir folder;
    assert(folder.isValid());
    assert(QDir(folder.path()).mkdir(QStringLiteral("translations")));
    QFile dictionary(folder.filePath(QStringLiteral("translations/custom_zh.json")));
    assert(dictionary.open(QIODevice::WriteOnly));
    const QByteArray valid = R"({"templates":{"File {file:path} loaded":"已加载：{file:path}"}})";
    assert(dictionary.write(valid) == valid.size());
    dictionary.close();
    loadDictionariesFromDir(folder.path().toStdWString());
    assert(g_dictionaryReady.load() && g_dictionaryEntries.empty());
    const TextScope owner(TextRole::DisplayLabel, true);
    assert(displayTranslation(QStringLiteral("File C:/场景/测试.hip loaded")) ==
           QStringLiteral("已加载：C:/场景/测试.hip"));
    assert(dictionary.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const QByteArray invalid = R"({"templates":{"File {file:text} loaded":"已加载：{file:text}"}})";
    assert(dictionary.write(invalid) == invalid.size());
    dictionary.close();
    loadDictionariesFromDir(folder.path().toStdWString());
    assert(!g_dictionaryReady.load());
    g_placeholderTemplates.clear();
    g_lookupCache.clear();
    std::cout << "PASS: template-only dictionaries work; invalid templates preserve English\n";
}

void verifyNativeCaptureParentBudget() {
    std::array<void *, 100> seeds{};
    seeds.fill(reinterpret_cast<void *>(0x1000));
    unsigned calls = 0;
    bool truncated = false;
    const auto roots = HoudiniChineseNativeTraversal::uniqueRoots(
        seeds.data(), seeds.size(), [&calls](void *node) -> void * {
            ++calls;
            return reinterpret_cast<void *>(reinterpret_cast<std::uintptr_t>(node) + 16);
        }, 12, truncated);
    assert(calls == 12 && truncated && roots.size() == 1);
    const auto empty = HoudiniChineseNativeTraversal::uniqueRoots(
        seeds.data(), seeds.size(), [&calls](void *) -> void * {
            ++calls; return nullptr;
        }, 0, truncated);
    assert(empty.empty() && calls == 12);
    truncated = false;
    const auto normal = HoudiniChineseNativeTraversal::uniqueRoots(
        seeds.data(), seeds.size(), [](void *node) -> void * {
            return node == reinterpret_cast<void *>(0x1000)
                       ? reinterpret_cast<void *>(0x2000) : nullptr;
        }, 300, truncated);
    assert(!truncated && normal.size() == 1 && normal[0] == reinterpret_cast<void *>(0x2000));
    std::cout << "PASS: native parent traversal has one shared budget and deduplicates normal roots\n";
}

int benchmarkTranslation() {
    PROCESS_MEMORY_COUNTERS_EX before{};
    before.cb = sizeof(before);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&before), sizeof(before));
    QElapsedTimer timer;
    timer.start();
    loadDictionariesFromDir(QDir(QStringLiteral("source")).absolutePath().toStdWString());
    assert(g_dictionaryReady.load());
    const qint64 loadMs = timer.elapsed();
    PROCESS_MEMORY_COUNTERS_EX after{};
    after.cb = sizeof(after);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&after), sizeof(after));
    const QStringList queries = {"File", "Performance Monitor", "Open Template", "concrete",
        "Rough_Glass", "Wireframe Over Ghost Surfacez", "Completely Unknown Rendering Wording"};
    QJsonObject results;
    results["dictionary_entries"] = static_cast<qint64>(g_dictionaryEntries.size());
    results["dictionary_load_ms"] = loadMs;
    results["process_private_bytes_delta"] = static_cast<qint64>(after.PrivateUsage) - static_cast<qint64>(before.PrivateUsage);
    const auto measure = [&](const char *name, int iterations, auto lookup) {
        qint64 hits = 0;
        timer.restart();
        for (int i = 0; i < iterations; ++i)
            hits += !lookup(queries[i % queries.size()]).isEmpty();
        QJsonObject entry;
        entry["calls"] = iterations;
        entry["hits"] = hits;
        entry["microseconds_per_call"] = qreal(timer.nsecsElapsed()) / iterations / 1000.0;
        results[name] = entry;
    };
    g_lookupCache.clear();
    measure("uncached_lookup", 2000, [](const QString &text) { return lookupTranslationUncached(text); });
    {
        const TextScope owner(TextRole::DisplayLabel, true);
        for (const QString &query : queries) (void)displayTranslation(query);
        measure("cached_display", 200000, [](const QString &text) { return displayTranslation(text); });
        g_enabled.store(false);
        measure("english_disabled", 200000, [](const QString &text) { return displayTranslation(text); });
        g_enabled.store(true);
    }
    {
        const TextScope input(TextRole::UserValue);
        measure("protected_input", 200000, [](const QString &text) { return displayTranslation(text); });
    }
    std::cout << QJsonDocument(results).toJson(QJsonDocument::Indented).toStdString();
    return 0;
}

bool sameScalar(qreal left, qreal right) {
    return std::abs(left - right) < 0.001;
}

void verifyDialogTemplates() {
    QFile dictionary(QStringLiteral("source/translations/dictionary_menus_tools_zh.json"));
    assert(dictionary.open(QIODevice::ReadOnly));
    HoudiniChineseJson::DictionaryDocument document;
    assert(HoudiniChineseJson::parseDictionaryDocument(
        dictionary.readAll().toStdString(), document));
    assert(document.hasTemplates && document.templates.size() == 8);
    for (const auto &entry : document.templates)
        assert(g_placeholderTemplates.addOrAssign(
            QString::fromUtf8(entry.first.data(), static_cast<qsizetype>(entry.first.size())),
            QString::fromUtf8(entry.second.data(), static_cast<qsizetype>(entry.second.size()))));
    for (const QString &source : {QStringLiteral("Open Template"),
                                 QStringLiteral("UV Connectivity"),
                                 QStringLiteral("Edge Cut Connectivity")}) {
        const auto key = source.toUtf8().toStdString();
        assert(findDictionaryExact(source) == QString::fromUtf8(document.translations.at(key)));
    }
    g_enabled.store(true);
    for (const QString &path : {QStringLiteral("untitled.hip"),
                               QStringLiteral("C:/Scenes/Rough&Glass.hip"),
                               QStringLiteral("C:/工程/材质测试&灯光.hip"),
                               QStringLiteral("C:/Scenes/") + QString(256, QLatin1Char('a')) + QStringLiteral(".hip")}) {
        const QString source = QStringLiteral("Save changes to \"%1\" before exiting?").arg(path);
        const QString expected = QStringLiteral("退出前是否保存“%1”的更改？").arg(path);
        const QString originalSource = source;
        assert(displayTranslation(source) == expected);
        assert(displayQuickSceneGraphTranslation(source).isEmpty()); // No label owner.
        {
            ScopedQuickDisplayText quickLabel;
            assert(displayQuickSceneGraphTranslation(source) == expected);
        }
        assert(displayTranslation(QStringLiteral("Overwrite existing file \"%1\"?").arg(path)) ==
               QStringLiteral("是否覆盖现有文件“%1”？").arg(path));
        assert(displayTranslation(QStringLiteral("Failed to open %1.").arg(path)) ==
               QStringLiteral("无法打开“%1”。").arg(path));
        assert(displayTranslation(QStringLiteral("Load warnings for %1").arg(path)) ==
               QStringLiteral("加载“%1”时出现警告").arg(path));
        {
            TextScope input(TextRole::UserValue);
            assert(displayTranslation(source).isEmpty());
            assert(displayQuickLabelTranslation(source).isEmpty());
            ScopedQuickDisplayText quickLabel;
            assert(displayQuickSceneGraphTranslation(source).isEmpty());
        }
        g_enabled.store(false);
        assert(displayTranslation(source).isEmpty());
        g_enabled.store(true);
        assert(source == originalSource);
    }
    for (const QString &invalidPath : {QStringLiteral(""), QStringLiteral("bad\"name.hip"),
                                      QStringLiteral("bad\nname.hip"), QStringLiteral("bad\tname.hip"),
                                      QString(1025, QLatin1Char('a'))})
        assert(g_placeholderTemplates.lookup(
            QStringLiteral("Save changes to \"%1\" before exiting?").arg(invalidPath)).isEmpty());
    assert(displayTranslation(QStringLiteral("中文提示 Open Template")).isEmpty());
    assert(displayTranslation(QStringLiteral("Save changes to \"a.hip\" before exiting? extra")).isEmpty());
    HoudiniChinesePlaceholders::Catalog numeric;
    assert(numeric.addOrAssign(QStringLiteral("Frame {n:int}"), QStringLiteral("帧 {n:int}")));
    assert(numeric.lookup(QStringLiteral("Frame 42")) == QStringLiteral("帧 42"));
    assert(numeric.lookup(QStringLiteral("Frame file.hip")).isEmpty());
    assert(!numeric.addOrAssign(QStringLiteral("Value {v:text}"), QStringLiteral("值 {v:text}")));
    std::cout << "PASS: actual dialog dictionary, bounded path templates, Unicode/ampersand/long "
                 "paths preserved, exact sentence/input/English protection and numeric types\n";
}

void verifyFullwidthAndNativeOwner() {
    g_enabled.store(true);
    assert(displayTranslation(QStringLiteral("Ｆｉｌｅ")) == displayText);
    assert(displayTranslation(QStringLiteral("Ｒｏｕｇｈ_Ｇｌａｓｓ")) ==
           QStringLiteral("粗糙玻璃"));
    // Full-width punctuation/operators are deliberately not folded.
    assert(displayTranslation(QStringLiteral("Ｒｏｕｇｈ＿Ｇｌａｓｓ")).isEmpty());
    assert(displayTranslation(QStringLiteral("文件")).isEmpty());
    assert(displayTranslation(QStringLiteral("カタカナ")).isEmpty());
    assert(displayTranslation(QStringLiteral("한국어")).isEmpty());
    const QFontMetricsF metrics(QApplication::font());
    const qreal original = g_fmfHAdv(&metrics, sourceText, -1);
    const qreal translated = g_fmfHAdv(&metrics, displayText, -1) + cjkPadF(&metrics);
    assert(sameScalar(hookedUiOwnedFontFHAdv(&metrics, sourceText, -1), original));
    {
        TextScope label(TextRole::DisplayLabel);
        assert(sameScalar(hookedUiOwnedFontFHAdv(&metrics, sourceText, -1), original));
        ScopedAllowHoudiniUiText provenNativeLabel;
        assert(sameScalar(hookedUiOwnedFontFHAdv(&metrics, sourceText, -1), translated));
        TextScope value(TextRole::UserValue);
        assert(sameScalar(hookedUiOwnedFontFHAdv(&metrics, sourceText, -1), original));
        assert(displayTranslation(QStringLiteral("Ｆｉｌｅ")).isEmpty());
    }
    assert(HoudiniChineseTextContext::current.role == TextRole::Unknown);
    std::cout << "PASS: fullwidth Latin reaches normalized lookup, actual East "
                 "Asian text is preserved, libRE width requires native UI owner\n";
}

void preferredSizeProbe(void *, int &minimumWidth, int &minimumHeight,
                        int &preferredWidth, int &preferredHeight,
                        int &maximumWidth, int &maximumHeight) {
    const QFontMetricsF metrics(QApplication::font());
    preferredWidth = qRound(hookedUiOwnedFontFHAdv(&metrics, sourceText, -1));
    minimumWidth = maximumWidth = preferredWidth;
    minimumHeight = preferredHeight = maximumHeight = 20;
}

void verifyNativePreferredOwner() {
    UI_Text base;
    PreferredLabelFixture label;
    PreferredInputFixture input;
    assert(nativeLookTextRole(&base) == TextRole::Unknown);
    assert(nativeLookTextRole(&label) == TextRole::DisplayLabel);
    assert(nativeLookTextRole(&input) == TextRole::UserValue);
    g_uiTextPreferredSizes = &preferredSizeProbe;
    const QFontMetricsF metrics(QApplication::font());
    const int original = qRound(g_fmfHAdv(&metrics, sourceText, -1));
    const int translated = qRound(g_fmfHAdv(&metrics, displayText, -1) + cjkPadF(&metrics));
    const auto preferred = [](void *look) {
        int minWidth = -1, minHeight = -1, width = -1, height = -1;
        int maxWidth = -1, maxHeight = -1;
        hookedUITextPreferredSizes(look, minWidth, minHeight, width, height,
                                   maxWidth, maxHeight);
        assert(minWidth == width && maxWidth == width && height == 20);
        return width;
    };
    g_enabled.store(true);
    assert(preferred(&base) == original);
    assert(preferred(&label) == translated);
    assert(preferred(&input) == original);
    {
        TextScope outerInput(TextRole::UserValue);
        assert(preferred(&label) == original);
    }
    g_enabled.store(false);
    assert(preferred(&label) == original);
    g_uiTextPreferredSizes = nullptr;
    assert(HoudiniChineseTextContext::current.role == TextRole::Unknown);
    assert(!g_activeNativeLookDecision.object);
    std::cout << "PASS: actual preferred-size adapter proves derived native "
                 "labels, excludes base/input types and restores nested ownership\n";
}

void verifyAdapters(bool enabled, bool protectedValue) {
    g_enabled.store(enabled);
    TextScope owner(protectedValue ? TextRole::UserValue : TextRole::DisplayLabel);
    const bool translated = enabled && !protectedValue;
    const QString &expectedText = translated ? displayText : sourceText;
    const QFontMetrics metrics(QApplication::font());
    const QFontMetricsF metricsF(QApplication::font());
    const int padding = translated ? cjkPad(&metrics) : 0;
    const qreal paddingF = translated ? cjkPadF(&metricsF) : 0;
    for (int length : {-1, static_cast<int>(sourceText.size())}) {
        const int expectedLength = translated ? -1 : length;
        assert(hookedFontHAdv(&metrics, sourceText, length) ==
               g_fmHAdv(&metrics, expectedText, expectedLength) + padding);
        assert(sameScalar(hookedFontFHAdv(&metricsF, sourceText, length),
                    g_fmfHAdv(&metricsF, expectedText, expectedLength) + paddingF));
    }
    for (int length : {0, 1, 3}) {
        assert(hookedFontHAdv(&metrics, sourceText, length) ==
               g_fmHAdv(&metrics, sourceText, length));
        assert(sameScalar(hookedFontFHAdv(&metricsF, sourceText, length),
                    g_fmfHAdv(&metricsF, sourceText, length)));
    }

    const int flags = Qt::TextSingleLine;
    QRect expectedRect, actualRect;
    QSize expectedSize, actualSize;
    QRectF expectedRectF, actualRectF;
    QSizeF expectedSizeF, actualSizeF;
    const QRect bounds(0, 0, 1000, 80);
    const QRectF boundsF(bounds);
    const auto addPadding = [padding](QRect rectangle) {
        rectangle.setWidth(rectangle.width() + padding);
        return rectangle;
    };
    const auto addPaddingF = [paddingF](QRectF rectangle) {
        rectangle.setWidth(rectangle.width() + paddingF);
        return rectangle;
    };
    g_fmBRect(&metrics, &expectedRect, expectedText);
    hookedFontBRect(&metrics, &actualRect, sourceText);
    assert(actualRect == addPadding(expectedRect));
    g_fmBRectRect(&metrics, &expectedRect, bounds, flags, expectedText, 0, nullptr);
    hookedFontBRectRect(&metrics, &actualRect, bounds, flags, sourceText, 0, nullptr);
    assert(actualRect == addPadding(expectedRect));
    g_fmBRectXYWH(&metrics, &expectedRect, 0, 0, 1000, 80, flags,
                 expectedText, 0, nullptr);
    hookedFontBRectXYWH(&metrics, &actualRect, 0, 0, 1000, 80, flags,
                       sourceText, 0, nullptr);
    assert(actualRect == addPadding(expectedRect));
    g_fmTBRect(&metrics, &expectedRect, expectedText);
    hookedFontTBRect(&metrics, &actualRect, sourceText);
    assert(actualRect == addPadding(expectedRect));
    g_fmSize(&metrics, &expectedSize, flags, expectedText, 0, nullptr);
    expectedSize.rwidth() += padding;
    hookedFontSize(&metrics, &actualSize, flags, sourceText, 0, nullptr);
    assert(actualSize == expectedSize);

    g_fmfBRect(&metricsF, &expectedRectF, expectedText);
    hookedFontFBRect(&metricsF, &actualRectF, sourceText);
    assert(actualRectF == addPaddingF(expectedRectF));
    g_fmfBRectRect(&metricsF, &expectedRectF, boundsF, flags, expectedText, 0, nullptr);
    hookedFontFBRectRect(&metricsF, &actualRectF, boundsF, flags, sourceText, 0, nullptr);
    assert(actualRectF == addPaddingF(expectedRectF));
    g_fmfTBRect(&metricsF, &expectedRectF, expectedText);
    hookedFontFTBRect(&metricsF, &actualRectF, sourceText);
    assert(actualRectF == addPaddingF(expectedRectF));
    g_fmfSize(&metricsF, &expectedSizeF, flags, expectedText, 0, nullptr);
    expectedSizeF.rwidth() += paddingF;
    hookedFontFSize(&metricsF, &actualSizeF, flags, sourceText, 0, nullptr);
    assert(actualSizeF == expectedSizeF);

    // Calling this executable's imports must retain original host metrics.
    assert(metrics.horizontalAdvance(sourceText) ==
           g_fmHAdv(&metrics, sourceText, -1));
    assert(sameScalar(metricsF.horizontalAdvance(sourceText),
                g_fmfHAdv(&metricsF, sourceText, -1)));
    assert(sourceText == QStringLiteral("File"));
}

struct Geometry {
    QRect menuBarItem;
    QSize menuBarHint;
    QRect menuItem;
    QSize menuHint;
    QRect tab;
    bool operator==(const Geometry &other) const {
        return menuBarItem == other.menuBarItem &&
               menuBarHint == other.menuBarHint && menuItem == other.menuItem &&
               menuHint == other.menuHint && tab == other.tab;
    }
};

void verifyNativeElision() {
    const auto actualRanges = g_nativeUiElisionCallers;
    g_nativeUiElisionCallers = {};
    g_nativeUiElisionCallers[0] = {0x1000, 0x2000};
    const void *knownCaller = reinterpret_cast<void *>(0x1100);
    const void *unknownCaller = reinterpret_cast<void *>(0x2200);
    const QFontMetrics metrics(QApplication::font());
    const QFontMetricsF metricsF(QApplication::font());
    for (const QString &source : {QStringLiteral("Render Test Scenes"),
                                 QStringLiteral("Performance Monitor")}) {
        const QString originalSource = source;
        const QString translation = lookupTranslation(source);
        assert(!translation.isEmpty());
        for (Qt::TextElideMode mode : {Qt::ElideLeft, Qt::ElideMiddle, Qt::ElideRight}) {
            for (int width : {60, 130, 1000}) {
                QString native, expected, display;
                g_fmElide(&metrics, &native, source, mode, width, 0);
                g_fmElide(&metrics, &expected, translation, mode, width, 0);
                g_enabled.store(true);
                nativeUiFontElide(&metrics, &display, source, mode, width, 0, knownCaller);
                assert(display == expected); // Translate the COMPLETE key before Qt truncates.
                nativeUiFontElide(&metrics, &display, source, mode, width, 0, unknownCaller);
                assert(display == native);
                // A generic caller into the installed ABI wrapper is not a label painter.
                hookedNativeUiFontElide(&metrics, &display, source, mode, width, 0);
                assert(display == native);
                {
                    TextScope input(TextRole::UserValue);
                    nativeUiFontElide(&metrics, &display, source, mode, width, 0, knownCaller);
                    assert(display == native);
                }
                g_enabled.store(false);
                nativeUiFontElide(&metrics, &display, source, mode, width, 0, knownCaller);
                assert(display == native);
                g_fmfElide(&metricsF, &native, source, mode, width, 0);
                g_fmfElide(&metricsF, &expected, translation, mode, width, 0);
                g_enabled.store(true);
                nativeUiFontFElide(&metricsF, &display, source, mode, width, 0, knownCaller);
                assert(display == expected);
                nativeUiFontFElide(&metricsF, &display, source, mode, width, 0, unknownCaller);
                assert(display == native);
                {
                    TextScope input(TextRole::UserValue);
                    nativeUiFontFElide(&metricsF, &display, source, mode, width, 0, knownCaller);
                    assert(display == native);
                }
                g_enabled.store(false);
                nativeUiFontFElide(&metricsF, &display, source, mode, width, 0, knownCaller);
                assert(display == native);
            }
        }
        assert(source == originalSource);
    }
    g_nativeUiElisionCallers = actualRanges;
    std::cout << "PASS: native UI elision translates full keys first; integer/float, "
                 "left/middle/right, narrow/wide, unknown/input and English protected\n";
}

void verifyWidgetGeometry() {
    QWidget root;
    root.setAttribute(Qt::WA_DontShowOnScreen);
    root.resize(900, 200);
    auto *layout = new QVBoxLayout(&root);
    auto *menuBar = new QMenuBar(&root);
    menuBar->setNativeMenuBar(false);
    auto *menu = new QMenu(sourceText, menuBar);
    QAction *menuAction = menuBar->addMenu(menu);
    QAction *itemAction = menu->addAction(sourceText);
    menu->addAction(QStringLiteral("Edit"));
    auto *tabs = new QTabBar(&root);
    tabs->setExpanding(false);
    tabs->addTab(sourceText);
    tabs->addTab(QStringLiteral("Edit"));
    layout->addWidget(menuBar);
    layout->addWidget(tabs);
    g_oneShotShortcutTarget = &root;
    g_enabled.store(false);
    root.show();
    menu->ensurePolished();
    const auto geometry = [&] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        QCoreApplication::processEvents();
        return Geometry{menuBar->actionGeometry(menuAction), menuBar->sizeHint(),
                        menu->actionGeometry(itemAction), menu->sizeHint(),
                        tabs->tabRect(0)};
    };
    const auto toggle = [&](bool enabled) {
        g_enabled.store(enabled);
        refreshLanguageDisplay();
        return geometry();
    };
    for (int fontPass = 0; fontPass < 2; ++fontPass) {
        if (fontPass) {
            QFont larger = root.font();
            larger.setPixelSize(23);
            root.setFont(larger);
            menu->setFont(larger); // Popup windows do not inherit root font.
        }
        const Geometry english = toggle(false);
        for (int cycle = 0; cycle < 3; ++cycle) {
            const Geometry chinese = toggle(true);
            std::cout << "font=" << fontPass << " cycle=" << cycle
                      << " bar=" << english.menuBarItem.width() << "/"
                      << chinese.menuBarItem.width() << " menu="
                      << english.menuHint.width() << "/" << chinese.menuHint.width()
                      << " tab=" << english.tab.width() << "/"
                      << chinese.tab.width() << std::endl;
            assert(chinese.menuBarItem.width() > english.menuBarItem.width());
            assert(chinese.menuHint.width() > english.menuHint.width());
            assert(chinese.tab.width() > english.tab.width());
            assert(toggle(false) == english);
            assert(menuAction->text() == sourceText);
            assert(itemAction->text() == sourceText);
            assert(menu->title() == sourceText);
            assert(tabs->tabText(0) == sourceText);
        }
    }
    g_oneShotShortcutTarget = nullptr;
    std::cout << "PASS: real QMenuBar/QMenu/QTabBar IAT geometry, repeated "
                 "language switches, font change and exact English restoration\n";
}

QImage drawImage(bool enabled, bool useHook, const QString &text) {
    g_enabled.store(enabled);
    QImage image(600, 80, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.setFont(QApplication::font());
    painter.setPen(Qt::black);
    if (useHook)
        hookedDrawRect(&painter, QRect(0, 0, 580, 70), Qt::AlignLeft, text, nullptr);
    else
        g_drawRect(&painter, QRect(0, 0, 580, 70), Qt::AlignLeft, text, nullptr);
    painter.end();
    return image;
}

void verifyExportAndInput() {
    const HMODULE gui = GetModuleHandleW(L"Qt6Gui.dll");
    g_drawRect = reinterpret_cast<DrawRect>(GetProcAddress(
        gui, "?drawText@QPainter@@QEAAXAEBVQRect@@HAEBVQString@@PEAV2@@Z"));
    assert(g_drawRect);
    const QImage original = drawImage(false, false, sourceText);
    assert(drawImage(true, true, sourceText) == original);
    assert(drawImage(false, false, displayText) != original);
    {
        HoudiniChinesePaintBoundary::UiPaintScope uiCache(true);
        assert(drawImage(true, true, sourceText) ==
               drawImage(false, false, displayText));
        TextScope input(TextRole::UserValue);
        assert(drawImage(true, true, sourceText) == original);
    }
    QPicture recording;
    QPainter recorder(&recording);
    {
        HoudiniChinesePaintBoundary::UiPaintScope uiCache(true);
        assert(!HoudiniChinesePaintBoundary::allowsTranslation(&recorder));
    }
    recorder.end();
    QLineEdit input;
    input.setText(sourceText);
    input.setReadOnly(true);
    g_enabled.store(true);
    assert(displayTranslationForDevice(&input, sourceText).isEmpty());
    assert(input.text() == sourceText);
    std::cout << "PASS: actual draw adapter preserves exported image pixels, "
                 "UI cache translates, input and recording remain protected\n";
}

class BudgetModel final : public QAbstractItemModel {
public:
    mutable qsizetype calls = 0, headers = 0, indexes = 0, values = 0;
    int advertisedRows = 2, advertisedColumns = 2;
    bool invalidIndexes = false;
    int rowCount(const QModelIndex & = {}) const override {
        ++calls;
        return advertisedRows;
    }
    int columnCount(const QModelIndex & = {}) const override {
        ++calls;
        return advertisedColumns;
    }
    QVariant headerData(int, Qt::Orientation, int) const override {
        ++calls; ++headers;
        return {};
    }
    QModelIndex index(int row, int column, const QModelIndex & = {}) const override {
        ++calls; ++indexes;
        return invalidIndexes ? QModelIndex{} : createIndex(row, column);
    }
    QModelIndex parent(const QModelIndex &) const override { return {}; }
    QVariant data(const QModelIndex &, int) const override {
        ++calls; ++values;
        return {};
    }
    bool hasChildren(const QModelIndex & = {}) const override {
        ++calls;
        return false;
    }
};

void exerciseCaptureAndShortcutBoundaries() {
    constexpr qsizetype limit = 40;
    BudgetModel giant;
    giant.advertisedRows = giant.advertisedColumns = (std::numeric_limits<int>::max)();
    QSet<QAbstractItemModel *> visited;
    captureWholeModel(&giant, visited, limit);
    assert(giant.calls == limit && giant.headers > 0 && giant.indexes == 0);
    captureWholeModel(&giant, visited, limit);
    assert(giant.calls == limit); // A previously visited model is skipped.

    BudgetModel invalid;
    invalid.advertisedRows = invalid.advertisedColumns = (std::numeric_limits<int>::max)();
    invalid.invalidIndexes = true;
    qsizetype remaining = limit;
    captureModelTree(&invalid, remaining);
    assert(remaining == 0 && invalid.calls == limit && invalid.indexes > 0);
    assert(invalid.values == 0);

    BudgetModel shared;
    visited.clear();
    captureWholeModel(&shared, visited, limit);
    assert(shared.calls == limit && shared.headers == 16 && shared.values > 0);
    BudgetModel noAccess;
    visited.clear();
    captureWholeModel(&noAccess, visited, 0);
    assert(noAccess.calls == 0 && visited.isEmpty());

    RefreshEventFilter filter;
    QObject receiver;
    g_swallowedShortcutKeys.insert(Qt::Key_F8);
    g_swallowedShortcutKeys.insert(Qt::Key_F9);
    QEvent deactivated(QEvent::ApplicationDeactivate);
    assert(!filter.eventFilter(&receiver, &deactivated));
    assert(g_swallowedShortcutKeys.isEmpty());
    QKeyEvent laterRelease(QEvent::KeyRelease, Qt::Key_F8, Qt::NoModifier);
    assert(!filter.eventFilter(&receiver, &laterRelease));
    std::cout << "PASS: shared model access budget bounds huge dimensions, "
                 "invalid indexes and headers/tree; deactivation releases capture keys\n";
}

} // namespace

int main(int argc, char **argv) {
    // Set this process's test mode explicitly before any Qt application setup.
    assert(SetEnvironmentVariableW(L"HOUDINI_CHINESE_QT_INLINE", L"0"));
    QApplication app(argc, argv);
    if (argc == 2 && QByteArray(argv[1]) == "--benchmark") return benchmarkTranslation();
    verifyTemplateOnlyDictionary();
    verifyNativeCaptureParentBudget();
    prepareDictionary();
    assert(!qtInlineEnabled());
    installFontMeasurementHooks();
    assert(g_fontHooksInstalled && g_fontHookSlotCount > 0);
    assert(g_fmHAdv && g_fmfHAdv && g_fmSize && g_fmfSize &&
           g_fmBRect && g_fmfBRect && g_fmBRectRect && g_fmfBRectRect &&
           g_fmBRectXYWH && g_fmTBRect && g_fmfTBRect);
    verifyFullwidthAndNativeOwner();
    verifyNativePreferredOwner();
    for (int cycle = 0; cycle < 3; ++cycle) {
        verifyAdapters(false, false);
        verifyAdapters(true, false);
        verifyAdapters(true, true);
        verifyAdapters(false, false);
    }
    std::cout << "PASS: production integer/floating metrics adapters, all bounds "
                 "overloads, size, full/prefix lengths and input protection\n";
    verifyWidgetGeometry();
    verifyNativeElision();
    verifyDialogTemplates();
    verifyExportAndInput();
    verifyLegacyQuickAdapters();
    exerciseCaptureAndShortcutBoundaries();
    g_enabled.store(false);
    std::cout << "metrics_regression: PASS\n";
    return 0;
}
