#include "../../source/plugin_config.h"

#include <QtCore/QFile>
#include <QtCore/QSettings>
#include <QtCore/QTemporaryDir>

#include <cassert>
#include <iostream>

int main() {
    QTemporaryDir directory;
    assert(directory.isValid());
    const QString configPath = HoudiniChineseConfig::path(directory.path());
    assert(configPath.endsWith(QStringLiteral("HoudiniChinese.ini")));

    QString error;
    HoudiniChineseConfig::Values values =
        HoudiniChineseConfig::load(configPath, &error);
    assert(error.isEmpty());
    assert(values.toggleQtKey == Qt::Key_F3);
    assert(!values.captureEnabled);
    assert(QFile::exists(configPath));

    {
        QSettings settings(configPath, QSettings::IniFormat);
        settings.setValue(QStringLiteral("Plugin/version"), 1);
        settings.setValue(QStringLiteral("Hotkey/toggleQtKey"),
                          Qt::Key_F8);
        settings.setValue(QStringLiteral("Capture/enabled"), true);
        settings.sync();
        assert(settings.status() == QSettings::NoError);
    }
    values = HoudiniChineseConfig::load(configPath, &error);
    assert(error.isEmpty());
    assert(values.toggleQtKey == Qt::Key_F8);
    assert(values.captureEnabled);

    assert(HoudiniChineseConfig::saveToggleKey(
        configPath, Qt::Key_F9, &error));
    values = HoudiniChineseConfig::load(configPath, &error);
    assert(error.isEmpty());
    assert(values.toggleQtKey == Qt::Key_F9);
    assert(values.captureEnabled);

    {
        QSettings settings(configPath, QSettings::IniFormat);
        settings.setValue(QStringLiteral("Hotkey/toggleQtKey"), -123);
        settings.setValue(QStringLiteral("Capture/enabled"),
                          QStringLiteral("maybe"));
        settings.sync();
    }
    values = HoudiniChineseConfig::load(configPath, &error);
    assert(!error.isEmpty());
    assert(values.toggleQtKey == Qt::Key_F3);
    assert(!values.captureEnabled);

    std::cout << "plugin_config_test: OK\n";
    return 0;
}
