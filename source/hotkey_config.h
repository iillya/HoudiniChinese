#pragma once

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

namespace HoudiniChineseHotkey {

constexpr int kDefaultKey = Qt::Key_F3;

inline bool isSupported(int key) {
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

inline QString configPath(const QString &pluginDirectory) {
    return pluginDirectory.isEmpty()
        ? QString()
        : QDir(pluginDirectory).filePath(QStringLiteral("hotkeys.json"));
}

inline int load(const QString &path, QString *error = nullptr) {
    if (error)
        error->clear();
    if (path.isEmpty()) {
        if (error)
            *error = QStringLiteral("无法定位快捷键配置目录，使用 F3。");
        return kDefaultKey;
    }

    QFile file(path);
    if (!file.exists())
        return kDefaultKey;
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return kDefaultKey;
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(
        file.read(4097), &parseError);
    const QJsonObject object = document.object();
    const QJsonValue value = object.value(QStringLiteral("toggleQtKey"));
    const int key = value.toInt(-1);
    if (file.size() > 4096 ||
        parseError.error != QJsonParseError::NoError ||
        !document.isObject() ||
        object.value(QStringLiteral("version")).toDouble(-1) != 1 ||
        !value.isDouble() || value.toDouble() != key ||
        !isSupported(key)) {
        if (error)
            *error = QStringLiteral("快捷键配置无效，使用 F3。");
        return kDefaultKey;
    }
    return key;
}

inline bool save(const QString &path, int key, QString *error = nullptr) {
    if (error)
        error->clear();
    if (path.isEmpty() || !isSupported(key)) {
        if (error)
            *error = QStringLiteral("无效的配置路径或快捷键。");
        return false;
    }
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        if (error)
            *error = QStringLiteral("无法创建快捷键配置目录。");
        return false;
    }

    const QJsonObject object{
        {QStringLiteral("version"), 1},
        {QStringLiteral("toggleQtKey"), key},
    };
    const QByteArray bytes = QJsonDocument(object).toJson();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(bytes) != bytes.size() || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

} // namespace HoudiniChineseHotkey
