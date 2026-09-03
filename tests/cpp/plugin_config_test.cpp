#include "../../source/plugin_config.h"

#include <QtCore/QFile>
#include <QtCore/QSettings>
#include <QtCore/QTemporaryDir>

#include <cassert>
#include <iostream>

int main() {
    assert(HoudiniChineseConfig::isSupportedShortcut(
        QKeySequence(Qt::Key_F3)));
    assert(HoudiniChineseConfig::isSupportedShortcut(
        QKeySequence(Qt::Key_F12)));
    assert(!HoudiniChineseConfig::isSupportedShortcut(
        QKeySequence(Qt::Key_F13)));
    assert(HoudiniChineseConfig::isSupportedShortcut(
        QKeySequence(QStringLiteral("Ctrl+Shift+L"))));
    assert(HoudiniChineseConfig::isSupportedShortcut(
        QKeySequence(QStringLiteral("Shift+L"))));
    assert(!HoudiniChineseConfig::isSupportedShortcut(
        QKeySequence(QStringLiteral("Meta+L"))));
    assert(!HoudiniChineseConfig::isSupportedShortcut(
        QKeySequence(QStringLiteral("Meta+F3"))));
    assert(!HoudiniChineseConfig::isSupportedShortcut(
        QKeySequence(QStringLiteral("Ctrl+Meta+L"))));
    assert(!HoudiniChineseConfig::isSupportedShortcut(
        QKeySequence(QStringLiteral("A"))));
    assert(!HoudiniChineseConfig::isSupportedShortcut(QKeySequence{}));
    assert(!HoudiniChineseConfig::isSupportedShortcut(
        QKeySequence(QStringLiteral("Ctrl+K, Ctrl+C"))));
    const QKeySequence configured(QStringLiteral("Ctrl+Shift+L"));
    assert(HoudiniChineseConfig::shouldActivateShortcut(
        configured, configured[0], false, false));
    assert(!HoudiniChineseConfig::shouldActivateShortcut(
        configured, configured[0], false, true));
    assert(!HoudiniChineseConfig::shouldActivateShortcut(
        configured, configured[0], true, false));
    assert(!HoudiniChineseConfig::shouldActivateShortcut(
        configured, QKeyCombination(Qt::AltModifier, Qt::Key_L),
        false, false));

    QTemporaryDir directory;
    assert(directory.isValid());
    const QString configPath = HoudiniChineseConfig::path(directory.path());
    assert(configPath.endsWith(QStringLiteral("HoudiniChinese.ini")));

    QString error;
    HoudiniChineseConfig::Values values =
        HoudiniChineseConfig::load(configPath, &error);
    assert(error.isEmpty());
    assert(values.toggleShortcut == QKeySequence(Qt::Key_F3));
    assert(!values.captureEnabled);
    assert(QFile::exists(configPath));

    {
        QSettings settings(configPath, QSettings::IniFormat);
        settings.setValue(QStringLiteral("Plugin/version"), 1);
        settings.setValue(QStringLiteral("Hotkey/shortcut"),
                          QStringLiteral("Ctrl+Shift+L"));
        settings.setValue(QStringLiteral("Capture/enabled"), true);
        settings.setValue(QStringLiteral("Legacy/unused"), 1);
        settings.sync();
        assert(settings.status() == QSettings::NoError);
    }
    values = HoudiniChineseConfig::load(configPath, &error);
    assert(error.isEmpty());
    assert(values.toggleShortcut == QKeySequence(
        QStringLiteral("Ctrl+Shift+L")));
    assert(values.captureEnabled);

    assert(HoudiniChineseConfig::saveToggleShortcut(
        configPath, QKeySequence(QStringLiteral("Alt+F9")), &error));
    values = HoudiniChineseConfig::load(configPath, &error);
    assert(error.isEmpty());
    assert(values.toggleShortcut == QKeySequence(QStringLiteral("Alt+F9")));
    assert(values.captureEnabled);
    {
        QSettings settings(configPath, QSettings::IniFormat);
        assert(!settings.contains(QStringLiteral("Legacy/unused")));
    }

    {
        QSettings settings(configPath, QSettings::IniFormat);
        settings.setValue(QStringLiteral("Hotkey/shortcut"),
                          QStringLiteral("A"));
        settings.setValue(QStringLiteral("Capture/enabled"),
                          QStringLiteral("maybe"));
        settings.sync();
    }
    values = HoudiniChineseConfig::load(configPath, &error);
    assert(!error.isEmpty());
    assert(values.toggleShortcut == QKeySequence(Qt::Key_F3));
    assert(!values.captureEnabled);

    std::cout << "plugin_config_test: OK\n";
    return 0;
}
