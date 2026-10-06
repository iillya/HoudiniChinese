// Exercise the real package with genuine Qt runtimes, without installing an
// older Houdini. This fixture is not evidence of Houdini private-UI coverage.
#ifdef HC_FAKE_UT
// Deliberately provide no UT_StringHolder/StringRef implementation. A package
// compiled with HDK 22 must load without resolving those delayed imports.
__declspec(dllexport) unsigned UTgetHDKAPIVersion() { return 21000000; }
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../source/hooks/engine_compatibility.h"
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtGui/QKeyEvent>
#include <QtQml/QQmlComponent>
#include <QtQml/QQmlEngine>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>
#include <QtWidgets/QApplication>
#include <cstring>
#include <iostream>
#include <memory>

template<class Function> Function exported(HMODULE module, const char *name) {
    const FARPROC address = GetProcAddress(module, name);
    Function result = nullptr;
    static_assert(sizeof(result) == sizeof(address));
    std::memcpy(&result, &address, sizeof(result));
    return result;
}

int main(int argc, char **argv) {
    QApplication application(argc, argv);
    const bool directRejection = argc == 5 &&
        QByteArray(argv[4]) == "--expect-direct-rejection";
    if (argc != 4 && !directRejection) return 1;
    const QString package = QString::fromLocal8Bit(argv[1]);
    const QString output = QString::fromLocal8Bit(argv[2]);
    const QString variant = QString::fromLocal8Bit(argv[3]);
    const auto utPath = (QCoreApplication::applicationDirPath() + "/libUT.dll").toStdWString();
    if (!LoadLibraryW(utPath.c_str())) return 2;
    if (directRejection) {
        const auto path = (package + "/bin/HoudiniChineseEngine.dll").toStdWString();
        HMODULE engine = LoadLibraryW(path.c_str());
        if (!engine) return 20;
        const auto start = exported<BOOL (WINAPI *)()>(engine, "HoudiniChineseStartEngine");
        if (!start || start()) {
            std::cerr << "FAIL: direct engine startup bypassed host identity guard\n";
            return 21;
        }
        std::cout << "PASS: direct engine startup rejected incompatible stub host\n";
        return 0;
    }
    QQmlEngine qml;
    QQmlComponent component(&qml);
    component.setData(R"(
        import QtQuick
        Rectangle {
            width: 600; height: 180; color: "#202020"
            Text { objectName: "label"; x: 8; y: 8; text: "File"; color: "white"; font.pixelSize: 24 }
            Text { objectName: "rich"; x: 8; y: 60; text: "<b>File</b>"; textFormat: Text.RichText; color: "white"; font.pixelSize: 24 }
            TextInput { objectName: "input"; x: 8; y: 120; width: 400; height: 40; text: "File"; color: "white"; font.pixelSize: 24; cursorVisible: false }
        })", QUrl());
    std::unique_ptr<QObject> root(component.create());
    auto *item = qobject_cast<QQuickItem *>(root.get());
    if (!item) { std::cerr << component.errorString().toStdString(); return 3; }
    QQuickWindow window;
    window.resize(600, 180);
    item->setParentItem(window.contentItem());
    window.show();
    const auto loaderPath = (package + "/HoudiniChineseHook.dll").toStdWString();
    HMODULE loader = LoadLibraryW(loaderPath.c_str());
    if (!loader) return 4;
    using GetStatus = BOOL (WINAPI *)(HoudiniChineseEngine::LoaderStatus *, DWORD);
    using Observe = void (WINAPI *)(BOOL);
    using Report = BOOL (WINAPI *)(const wchar_t *);
    const auto status = exported<GetStatus>(loader, "HoudiniChineseGetLoaderStatus");
    const auto observe = exported<Observe>(loader, "HoudiniChineseEnableHookDiagnostics");
    const auto report = exported<Report>(loader, "HoudiniChineseRequestHookReport");
    if (!status || !observe || !report) return 5;
    const auto reportPath = (output + "/hooks.json").toStdWString();
    int stage = 0, attempts = 0, result = 1;
    QImage english, chinese;
    auto fail = [&](const char *message) {
        std::cerr << "FAIL: " << message << '\n';
        observe(FALSE);
        application.quit();
    };
    auto toggle = [&] {
        // Local QObject events in this isolated fixture; no OS input injection.
        QKeyEvent press(QEvent::KeyPress, Qt::Key_F3, Qt::NoModifier);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_F3, Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &press);
        QCoreApplication::sendEvent(&window, &release);
    };
    QTimer timer;
    timer.setInterval(700);
    QObject::connect(&timer, &QTimer::timeout, [&] {
        if (++attempts > 40) { fail("timed out"); return; }
        if (stage == 0) {
            HoudiniChineseEngine::LoaderStatus state;
            if (!status(&state, sizeof(state))) { fail("loader status unavailable"); return; }
            if (state.status == HoudiniChineseEngine::Status::Waiting ||
                state.status == HoudiniChineseEngine::Status::Starting) return;
            if (state.status != HoudiniChineseEngine::Status::Loaded) {
                std::cerr << "loader_status=" << static_cast<unsigned>(state.status)
                          << " error=" << state.error << '\n';
                fail("adaptive loader rejected host"); return;
            }
            if (state.host.hdk != 21000000 || state.host.houdiniMajor != 21) {
                fail("host fixture identity invalid"); return;
            }
            observe(TRUE);
            if (!report(reportPath.c_str())) return; // GUI initialization pending.
            toggle(); // Default Chinese -> English.
            ++stage;
        } else if (stage == 1) {
            english = window.grabWindow();
            if (english.isNull()) { fail("Quick rendering unavailable"); return; }
            toggle();
            ++stage;
        } else if (stage == 2) {
            chinese = window.grabWindow();
            if (chinese == english) { fail("Quick display did not translate"); return; }
            if (chinese.copy(0, 0, 500, 55) == english.copy(0, 0, 500, 55) ||
                chinese.copy(0, 55, 500, 60) == english.copy(0, 55, 500, 60)) {
                fail("plain or rich Quick label did not translate"); return;
            }
            if (chinese.copy(0, 115, 500, 60) != english.copy(0, 115, 500, 60)) {
                fail("input pixels changed"); return;
            }
            for (const char *name : {"label", "rich", "input"}) {
                auto *object = root->findChild<QObject *>(QString::fromLatin1(name));
                const QString expected = qstrcmp(name, "rich") == 0 ? "<b>File</b>" : "File";
                if (!object || object->property("text").toString() != expected) {
                    fail("source text was modified"); return;
                }
            }
            toggle();
            ++stage;
        } else if (stage == 3) {
            if (window.grabWindow() != english) { fail("English pixels did not restore"); return; }
            if (!report(reportPath.c_str())) { fail("report rejected"); return; }
            ++stage;
        } else {
            QFile file(QString::fromStdWString(reportPath));
            if (!file.open(QIODevice::ReadOnly)) { fail("report missing"); return; }
            const auto data = QJsonDocument::fromJson(file.readAll()).object();
            if (data["hdk_object_adapters_enabled"].toBool(true) ||
                data["hdk_object_adapters_unavailable"].toArray().size() != 3 ||
                data["quick_text_abi_variants"].toObject()["layout"] != variant ||
                data["quick_text_abi_variants"].toObject()["document"] != variant ||
                data["translation_enabled"].toBool(true)) {
                fail("capability report does not describe actual adapter selection"); return;
            }
            qint64 layoutCalls = 0, translatedDocument = 0;
            for (const auto &value : data["hooks"].toArray()) {
                const auto hook = value.toObject();
                if (hook["id"] == "hookedQSGInlineAddTextLayout")
                    layoutCalls = hook["observed_calls"].toInteger();
                if (hook["id"] == "hookedQSGInlineAddTextDocument")
                    translatedDocument = hook["translated_calls"].toInteger();
            }
            // Plain labels may already have a translated display cache from
            // QTextLayout::setText; rich labels exercise the node adapter.
            if (layoutCalls == 0 || translatedDocument == 0) {
                fail("Quick node adapters were not exercised"); return;
            }
            english.save(output + "/english.png");
            chinese.save(output + "/chinese.png");
            std::cout << "PASS: runtime Qt " << qVersion() << ", HDK mismatch, missing UT imports, "
                         "real Quick pixels, input protection, source preservation, English restore\n";
            observe(FALSE);
            result = 0;
            application.quit();
        }
    });
    timer.start();
    application.exec();
    return result;
}
#endif
