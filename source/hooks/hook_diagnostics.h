#pragma once

#include "hook_registry.h"
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QString>

namespace HoudiniChineseHooks {

// Explicit requests only, on the GUI thread. No original UI strings are saved.
inline QJsonObject hookReport(const HookRegistry &registry) {
    static constexpr const char *names[] = {
#define HC_HOOK_NAME(Id, Module, Symbol, Feature, Role, Strategy, Scenario) #Id,
        HC_HOOK_CATALOG(HC_HOOK_NAME)
#undef HC_HOOK_NAME
    };
    QJsonArray hooks;
    for (const HookSpec &spec : kHookSpecs) {
        const HookRecord &record = registry.record(spec.id);
        QJsonObject item;
        item["id"] = names[static_cast<std::size_t>(spec.id)];
        item["module"] = QString::fromWCharArray(spec.module);
        item["symbol"] = spec.symbol;
        item["feature"] = spec.feature;
        item["role"] = spec.role;
        item["permitted_strategy"] = spec.strategy;
        item["scenario"] = spec.scenario;
        item["state"] = record.state();
        item["inline_patched"] = record.inlinePatched;
        item["virtual_patched"] = record.virtualPatched;
        item["import_registered"] = record.importRegistered;
        item["current_import_slots"] = static_cast<qint64>(record.importSlots());
        item["attempts"] = static_cast<int>(record.attempts);
        item["inline_retry_limit_reached"] = record.retryLimited;
        item["last_error"] = static_cast<qint64>(record.lastError);
        item["last_error_stage"] = record.errorStage;
        item["diagnostics_incomplete"] = record.incompleteDiagnostics;
        item["observed_calls"] = static_cast<qint64>(record.counters.calls.load(std::memory_order_relaxed));
        item["translated_calls"] = static_cast<qint64>(record.counters.translated.load(std::memory_order_relaxed));
        item["lookup_misses"] = static_cast<qint64>(record.counters.lookupMisses.load(std::memory_order_relaxed));
        item["protected_calls"] = static_cast<qint64>(record.counters.protectedText.load(std::memory_order_relaxed));
        hooks.append(item);
    }
    QJsonObject result;
    result["schema"] = "houdini-chinese-hook-report-v1";
    result["verified_baseline"] = "Houdini 22.0.368 / Qt 6.8.3 / Windows x64";
    result["runtime_qt"] = qVersion();
    result["observation_enabled"] = registry.observing();
    result["generation"] = static_cast<qint64>(registry.generation());
    result["coverage_note"] = "Counters are historical observations, not proof of complete UI coverage. "
        "An unexercised scenario may have zero calls. Import fallback covers import callers only.";
    result["hooks"] = hooks;
    return result;
}

inline bool writeHookReport(const QString &path, const QJsonObject &report) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const QByteArray data = QJsonDocument(report).toJson(QJsonDocument::Indented);
    return file.write(data) == data.size() && file.commit();
}

} // namespace HoudiniChineseHooks
