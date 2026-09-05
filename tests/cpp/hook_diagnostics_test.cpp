#include "../../source/hooks/hook_diagnostics.h"
#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <cassert>
#include <cstdio>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    using namespace HoudiniChineseHooks;
    HookRegistry registry;
    const auto id = HookId::hookedRERenderPutCString;
    registry.resolve(id, 0x1000, 0x1100);
    registry.registerImport(reinterpret_cast<void *>(0x1100));
    auto report = hookReport(registry);
    assert(report["hooks"].toArray().size() == static_cast<qsizetype>(kHookCount));
    const auto get = [id](const QJsonObject &data) {
        return data["hooks"].toArray()[static_cast<qsizetype>(id)].toObject();
    };
    assert(get(report)["state"] == "import_registered_not_patched");
    assert(get(report)["current_import_slots"].toInteger() == 0);
    registry.importResult(reinterpret_cast<void *>(0x1100), 0x2000, 2, 0);
    registry.enableObservation(true);
    {
        HookObservation scope(registry, id);
        noteTranslationOutcome(TranslationOutcome::Translated);
    }
    report = hookReport(registry);
    assert(get(report)["state"] == "observed");
    assert(get(report)["current_import_slots"].toInteger() == 2);
    assert(get(report)["translated_calls"].toInteger() == 1);
    assert(get(report)["module"] == "libRE.dll");
    assert(get(report)["role"] == "draw");
    QTemporaryDir temporary;
    assert(temporary.isValid());
    const auto path = temporary.filePath("report.json");
    assert(writeHookReport(path, report));
    QFile file(path);
    assert(file.open(QIODevice::ReadOnly));
    assert(QJsonDocument::fromJson(file.readAll()).object() == report);
    assert(!writeHookReport(temporary.filePath("missing/report.json"), report));
    assert(!writeHookReport(temporary.path(), report));
    std::puts("hook_diagnostics_test: passed");
}
