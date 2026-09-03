#pragma once

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QString>
#include <QtCore/QTimer>

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <string>

#include "utf8_text.h"

// Development-only untranslated-string capture. Hook threads only copy misses
// into a preallocated hash table; JSON parsing, deduplication and disk I/O
// happen on the GUI thread. Nothing here modifies a Houdini widget, model or
// source text.
namespace HoudiniChineseCapture {

constexpr size_t kCaptureSlotCount = 65536;
constexpr size_t kCaptureArenaBytes = 32 * 1024 * 1024;

struct CaptureSlot final {
    // 0 = empty, 1 = writer owns it, 2 = ready, 3 = drained.
    std::atomic<uint32_t> state{0};
    uint64_t hash = 0;
    uint32_t offset = 0;
    uint32_t length = 0;
};

inline std::atomic_bool g_enabled{false};
inline std::unique_ptr<CaptureSlot[]> g_slots;
inline std::unique_ptr<char[]> g_arena;
inline std::atomic<uint32_t> g_arenaUsed{0};
inline std::atomic_bool g_arenaExhausted{false};
inline std::atomic_bool g_tableFull{false};
inline std::atomic<uint32_t> g_dropped{0};
inline QString g_outputPath;
inline std::map<std::string, std::string> g_captured;
inline bool g_writePending = false;

inline bool environmentEnabled() {
    wchar_t value[16] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"HOUDINI_CHINESE_CAPTURE", value,
        static_cast<DWORD>(std::size(value)));
    if (!length || length >= std::size(value))
        return false;
    return _wcsicmp(value, L"1") == 0 ||
           _wcsicmp(value, L"true") == 0 ||
           _wcsicmp(value, L"on") == 0;
}

inline bool isEnabled() noexcept {
    return g_enabled.load(std::memory_order_acquire);
}

inline bool equalsStored(const QString &text, qsizetype begin, qsizetype end,
                         const CaptureSlot &slot) noexcept {
    return HoudiniChineseUtf8::equals(
        text, begin, end, g_arena.get() + slot.offset, slot.length);
}

inline bool reserveArena(uint32_t length, uint32_t &offset) noexcept {
    uint32_t used = g_arenaUsed.load(std::memory_order_relaxed);
    for (;;) {
        if (used > kCaptureArenaBytes ||
            length > kCaptureArenaBytes - used) {
            g_arenaExhausted.store(true, std::memory_order_release);
            return false;
        }
        if (g_arenaUsed.compare_exchange_weak(
                used, used + length, std::memory_order_acq_rel,
                std::memory_order_relaxed)) {
            offset = used;
            return true;
        }
    }
}

inline void submit(const QString &source) noexcept {
    if (!isEnabled())
        return;
    if (g_arenaExhausted.load(std::memory_order_acquire) ||
        g_tableFull.load(std::memory_order_acquire)) {
        g_dropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    qsizetype begin = 0;
    qsizetype end = source.size();
    while (begin < end && source.at(begin).isSpace())
        ++begin;
    while (end > begin && source.at(end - 1).isSpace())
        --end;
    if (end - begin < 2 || end - begin > 4096)
        return;

    bool hasLetter = false;
    HoudiniChineseUtf8::forEachCodePoint(
        source, begin, end, [&hasLetter](uint32_t value) {
            hasLetter = hasLetter || QChar::isLetter(
                static_cast<char32_t>(value));
        });
    const HoudiniChineseUtf8::Stats stats =
        HoudiniChineseUtf8::stats(source, begin, end);
    if (!hasLetter || !stats.length)
        return;

    size_t slotIndex = static_cast<size_t>(stats.hash) & (kCaptureSlotCount - 1);
    for (size_t probe = 0; probe < kCaptureSlotCount; ++probe) {
        CaptureSlot &slot = g_slots[slotIndex];
        uint32_t state = slot.state.load(std::memory_order_acquire);
        if ((state == 2 || state == 3) && slot.hash == stats.hash &&
            slot.length == stats.length &&
            equalsStored(source, begin, end, slot)) {
            return;
        }
        if (state == 0) {
            uint32_t empty = 0;
            if (slot.state.compare_exchange_strong(
                    empty, 1, std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                uint32_t offset = 0;
                if (!reserveArena(stats.length + 1, offset)) {
                    slot.state.store(0, std::memory_order_release);
                    g_dropped.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                uint32_t position = 0;
                HoudiniChineseUtf8::forEachByte(
                    source, begin, end, [offset, &position](unsigned char value) {
                    g_arena[offset + position++] = static_cast<char>(value);
                });
                g_arena[offset + position] = '\0';
                slot.hash = stats.hash;
                slot.offset = offset;
                slot.length = position;
                slot.state.store(2, std::memory_order_release);
                return;
            }
        }
        slotIndex = (slotIndex + 1) & (kCaptureSlotCount - 1);
    }
    g_tableFull.store(true, std::memory_order_release);
    g_dropped.fetch_add(1, std::memory_order_relaxed);
}

inline bool loadExisting() {
    QFile file(g_outputPath);
    if (!file.exists())
        return true;
    if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024 * 1024)
        return false;
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return false;
    const QJsonValue translationsValue =
        document.object().value(QStringLiteral("translations"));
    if (!translationsValue.isObject())
        return false;
    const QJsonObject translations = translationsValue.toObject();
    for (auto iterator = translations.constBegin();
         iterator != translations.constEnd(); ++iterator) {
        if (!iterator.value().isString())
            return false;
        const QByteArray key = iterator.key().toUtf8();
        const QByteArray translatedValue = iterator.value().toString().toUtf8();
        g_captured.emplace(
            std::string(key.constData(), static_cast<size_t>(key.size())),
            std::string(translatedValue.constData(),
                        static_cast<size_t>(translatedValue.size())));
    }
    return true;
}

inline void flush() {
    if (!g_slots || !g_arena)
        return;
    bool changed = false;
    for (size_t index = 0; index < kCaptureSlotCount; ++index) {
        CaptureSlot &slot = g_slots[index];
        if (slot.state.load(std::memory_order_acquire) != 2)
            continue;
        try {
            changed = g_captured.emplace(
                std::string(g_arena.get() + slot.offset, slot.length), "").second ||
                changed;
            slot.state.store(3, std::memory_order_release);
        } catch (...) {
            // Leave the slot ready so the next timer tick can retry it.
        }
    }
    g_writePending = g_writePending || changed;
    if (!g_writePending || g_outputPath.isEmpty())
        return;

    QJsonObject translations;
    for (const auto &entry : g_captured) {
        translations.insert(QString::fromUtf8(
            entry.first.data(), static_cast<qsizetype>(entry.first.size())),
            QString::fromUtf8(
                entry.second.data(), static_cast<qsizetype>(entry.second.size())));
    }
    QJsonObject root{
        {QStringLiteral("$schema"), QStringLiteral("sp-translation-v1")},
        {QStringLiteral("id"), QStringLiteral("houdini-runtime-untranslated")},
        {QStringLiteral("language"), QStringLiteral("zh-CN")},
        {QStringLiteral("description"),
         QStringLiteral("统一翻译入口自动采集的未命中 UI 原文")},
        {QStringLiteral("captureDropped"),
         static_cast<double>(g_dropped.load(std::memory_order_relaxed))},
        {QStringLiteral("translations"), translations},
    };
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    QSaveFile file(g_outputPath);
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() &&
        file.commit()) {
        g_writePending = false;
    }
}

inline void initialize(const QString &pluginDirectory,
                       QCoreApplication *application) {
    if (!application || pluginDirectory.isEmpty())
        return;
    if (g_enabled.load(std::memory_order_acquire) || g_slots || g_arena)
        return;
    const QString flagPath = pluginDirectory + QStringLiteral("/capture.enabled");
    if (!environmentEnabled() && !QFileInfo::exists(flagPath))
        return;
    const QString translationsDirectory =
        pluginDirectory + QStringLiteral("/translations");
    if (!QDir().mkpath(translationsDirectory))
        return;
    g_outputPath = translationsDirectory +
        QStringLiteral("/untranslated_captured.pending.json");
    if (!loadExisting())
        return;
    std::unique_ptr<CaptureSlot[]> slots(
        new (std::nothrow) CaptureSlot[kCaptureSlotCount]);
    std::unique_ptr<char[]> arena(new (std::nothrow) char[kCaptureArenaBytes]);
    if (!slots || !arena)
        return;
    g_slots = std::move(slots);
    g_arena = std::move(arena);
    // Rewrite once through QSaveFile so older capture files gain current
    // metadata such as the explicit overflow counter.
    g_writePending = true;
    g_enabled.store(true, std::memory_order_release);

    auto *timer = new QTimer(application);
    timer->setInterval(2000);
    QObject::connect(timer, &QTimer::timeout, [] { flush(); });
    QObject::connect(application, &QCoreApplication::aboutToQuit, [] {
        g_enabled.store(false, std::memory_order_release);
        flush();
    });
    timer->start();
}

} // namespace HoudiniChineseCapture
