#pragma once

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QSettings>
#include <QtCore/QString>
#include <QtCore/Qt>

namespace HoudiniChineseConfig {

constexpr int kVersion = 1;
constexpr int kDefaultToggleKey = Qt::Key_F3;

struct Values final {
    int toggleQtKey = kDefaultToggleKey;
    bool captureEnabled = false;
};

inline bool isSupportedToggleKey(int key) noexcept {
    if ((key >= Qt::Key_F1 && key <= Qt::Key_F24) ||
        (key >= Qt::Key_A && key <= Qt::Key_Z) ||
        (key >= Qt::Key_0 && key <= Qt::Key_9)) {
        return true;
    }
    switch (key) {
    case Qt::Key_Space:
    case Qt::Key_Tab:
    case Qt::Key_Return:
    case Qt::Key_Backspace:
    case Qt::Key_Insert:
    case Qt::Key_Delete:
    case Qt::Key_Home:
    case Qt::Key_End:
    case Qt::Key_PageUp:
    case Qt::Key_PageDown:
    case Qt::Key_Left:
    case Qt::Key_Up:
    case Qt::Key_Right:
    case Qt::Key_Down:
        return true;
    default:
        return false;
    }
}

inline QString path(const QString &pluginDirectory) {
    return pluginDirectory.isEmpty()
        ? QString()
        : QDir(pluginDirectory).filePath(QStringLiteral("HoudiniChinese.ini"));
}

inline void setError(QString *error, const QString &message) {
    if (error && error->isEmpty())
        *error = message;
}

inline bool parseBoolean(const QVariant &value, bool &result) {
    const QString normalized = value.toString().trimmed().toLower();
    if (normalized == QStringLiteral("true") ||
        normalized == QStringLiteral("1") ||
        normalized == QStringLiteral("on")) {
        result = true;
        return true;
    }
    if (normalized == QStringLiteral("false") ||
        normalized == QStringLiteral("0") ||
        normalized == QStringLiteral("off")) {
        result = false;
        return true;
    }
    return false;
}

inline bool write(const QString &configPath, const Values &values,
                  QString *error = nullptr) {
    if (error)
        error->clear();
    if (configPath.isEmpty() ||
        !isSupportedToggleKey(values.toggleQtKey)) {
        setError(error, QStringLiteral("无效的配置路径或快捷键。"));
        return false;
    }
    if (!QDir().mkpath(QFileInfo(configPath).absolutePath())) {
        setError(error, QStringLiteral("无法创建配置目录。"));
        return false;
    }

    QSettings settings(configPath, QSettings::IniFormat);
    settings.setAtomicSyncRequired(true);
    settings.setValue(QStringLiteral("Plugin/version"), kVersion);
    settings.setValue(QStringLiteral("Hotkey/toggleQtKey"),
                      values.toggleQtKey);
    settings.setValue(QStringLiteral("Capture/enabled"),
                      values.captureEnabled);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        setError(error, QStringLiteral("无法写入 HoudiniChinese.ini。"));
        return false;
    }
    return true;
}

inline Values load(const QString &configPath, QString *error = nullptr) {
    if (error)
        error->clear();
    Values result;
    if (configPath.isEmpty()) {
        setError(error, QStringLiteral("无法定位插件配置目录，使用默认设置。"));
        return result;
    }
    if (!QFileInfo::exists(configPath)) {
        write(configPath, result, error);
        return result;
    }

    QSettings settings(configPath, QSettings::IniFormat);
    settings.setFallbacksEnabled(false);
    if (settings.status() != QSettings::NoError) {
        setError(error, QStringLiteral("配置文件无法读取，使用默认设置。"));
        return result;
    }

    bool versionOk = false;
    const int version = settings.value(
        QStringLiteral("Plugin/version"), -1).toInt(&versionOk);
    if (!versionOk || version != kVersion) {
        setError(error, QStringLiteral("配置版本无效，使用默认设置。"));
        return result;
    }

    bool keyOk = false;
    const int key = settings.value(
        QStringLiteral("Hotkey/toggleQtKey"), -1).toInt(&keyOk);
    if (keyOk && isSupportedToggleKey(key)) {
        result.toggleQtKey = key;
    } else {
        setError(error, QStringLiteral("快捷键配置无效，使用 F3。"));
    }

    bool capture = false;
    if (parseBoolean(settings.value(
            QStringLiteral("Capture/enabled"), false), capture)) {
        result.captureEnabled = capture;
    } else {
        setError(error, QStringLiteral("采集配置无效，保持关闭。"));
    }
    return result;
}

inline bool saveToggleKey(const QString &configPath, int key,
                          QString *error = nullptr) {
    if (!isSupportedToggleKey(key)) {
        if (error)
            *error = QStringLiteral("无效的快捷键。");
        return false;
    }
    Values values = load(configPath, error);
    values.toggleQtKey = key;
    return write(configPath, values, error);
}

} // namespace HoudiniChineseConfig
