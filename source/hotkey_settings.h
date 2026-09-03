#pragma once

#include "plugin_config.h"

#include <QtCore/QSet>
#include <QtGui/QFont>
#include <QtGui/QKeyEvent>
#include <QtGui/QKeySequence>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

// Plug-in-owned UI. It never modifies Houdini's shortcut table or scene data.
class HoudiniChineseHotkeyDialog final : public QDialog {
public:
    HoudiniChineseHotkeyDialog(QWidget *parent, int &currentKey,
                               bool &dialogOpen, const QString &configPath)
        : QDialog(parent), currentKey_(currentKey), dialogOpen_(dialogOpen),
          configPath_(configPath), pendingKey_(currentKey) {
        setWindowTitle(QStringLiteral("中英切换快捷键"));
        setObjectName(QStringLiteral("houdini_chinese_hotkey_settings"));
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowModality(Qt::WindowModal);
        setFixedWidth(580);
        setFont(QFont(QStringLiteral("Microsoft YaHei UI"), 10));
        setStyleSheet(QStringLiteral(
            "QDialog#houdini_chinese_hotkey_settings { background:#303030; }"
            "QDialog#houdini_chinese_hotkey_settings QLabel { color:#bdbdbd; background:transparent; font-size:20px; }"
            "QDialog#houdini_chinese_hotkey_settings QLabel#hotkeyInstruction { color:#e6e6e6; }"
            "QDialog#houdini_chinese_hotkey_settings QLabel#hotkeyError { color:#ffb4a8; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton { color:#e6e6e6; background:#3f3f3f; border:1px solid #565656; border-radius:4px; padding:7px 16px; min-height:28px; font-size:20px; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:hover { background:#4c4c4c; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:pressed { background:#333333; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:focus { border-color:#66aaff; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton#hotkeyCapture { min-height:28px; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton#hotkeyAccept { border-color:#66aaff; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:disabled { background:#353535; color:#888888; border-color:#565656; }"));

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 16, 16, 16);
        layout->setSpacing(10);
        auto *instruction = new QLabel(
            QStringLiteral("点击下方按钮，然后按下新的快捷键。"), this);
        instruction->setObjectName(QStringLiteral("hotkeyInstruction"));
        layout->addWidget(instruction);

        capture_ = new QPushButton(this);
        capture_->setObjectName(QStringLiteral("hotkeyCapture"));
        capture_->setAutoDefault(false);
        layout->addWidget(capture_);
        layout->addWidget(new QLabel(
            QStringLiteral("按 Esc 键取消录入。单击“确定”保存，下次启动时继续使用。"),
            this));

        error_ = new QLabel(this);
        error_->setObjectName(QStringLiteral("hotkeyError"));
        error_->setWordWrap(true);
        error_->hide();
        layout->addWidget(error_);

        auto *buttons = new QHBoxLayout;
        buttons->setSpacing(8);
        layout->addLayout(buttons);
        auto *reset = new QPushButton(QStringLiteral("重置"), this);
        auto *cancel = new QPushButton(QStringLiteral("取消"), this);
        ok_ = new QPushButton(QStringLiteral("确定"), this);
        ok_->setObjectName(QStringLiteral("hotkeyAccept"));
        reset->setAutoDefault(false);
        cancel->setAutoDefault(false);
        ok_->setDefault(true);
        buttons->addWidget(reset);
        buttons->addStretch();
        buttons->addWidget(cancel);
        buttons->addWidget(ok_);

        connect(capture_, &QPushButton::clicked, this, [this] {
            listening_ = true;
            clearError();
            ok_->setEnabled(false);
            capture_->setText(QStringLiteral("等待按键…"));
            capture_->setFocus();
        });
        connect(reset, &QPushButton::clicked, this, [this] {
            pendingKey_ = HoudiniChineseConfig::kDefaultToggleKey;
            clearError();
            stopListening();
        });
        connect(cancel, &QPushButton::clicked, this, [this] { reject(); });
        connect(ok_, &QPushButton::clicked, this, [this] { accept(); });

        stopListening();
        dialogOpen_ = true;
        QApplication::instance()->installEventFilter(this);
    }

    ~HoudiniChineseHotkeyDialog() override {
        if (QApplication::instance())
            QApplication::instance()->removeEventFilter(this);
        dialogOpen_ = false;
    }

protected:
    void accept() override {
        if (listening_)
            return;
        QString error;
        if (!HoudiniChineseConfig::saveToggleKey(
                configPath_, pendingKey_, &error)) {
            showError(QStringLiteral("保存失败：") + error);
            return;
        }
        currentKey_ = pendingKey_;
        QDialog::accept();
    }

    void reject() override {
        stopListening();
        QDialog::reject();
    }

    bool eventFilter(QObject *object, QEvent *event) override {
        if (object == this && event->type() == QEvent::WindowDeactivate) {
            heldKeys_.clear();
            stopListening();
        }
        auto *widget = qobject_cast<QWidget *>(object);
        if (!isVisible() || !widget || widget->window() != this)
            return false;
        if (event->type() != QEvent::KeyPress &&
            event->type() != QEvent::KeyRelease &&
            event->type() != QEvent::ShortcutOverride) {
            return false;
        }

        auto *key = static_cast<QKeyEvent *>(event);
        if (!listening_ && !heldKeys_.contains(key->key()))
            return false;
        if (event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        if (event->type() == QEvent::KeyRelease) {
            if (!key->isAutoRepeat())
                heldKeys_.remove(key->key());
            return true;
        }
        if (key->isAutoRepeat())
            return true;

        heldKeys_.insert(key->key());
        if (!listening_)
            return true;
        if (key->key() == Qt::Key_Escape) {
            stopListening();
            return true;
        }
        if (key->modifiers() != Qt::NoModifier ||
            !HoudiniChineseConfig::isSupportedToggleKey(key->key())) {
            showError(QStringLiteral(
                "请按单个字母、数字、功能键或导航键，不使用组合键。"));
            return true;
        }
        pendingKey_ = key->key();
        clearError();
        stopListening();
        return true;
    }

private:
    void clearError() {
        error_->clear();
        error_->hide();
    }

    void showError(const QString &message) {
        error_->setText(message);
        error_->show();
    }

    void stopListening() {
        listening_ = false;
        ok_->setEnabled(true);
        capture_->setText(
            QStringLiteral("当前：") +
            QKeySequence(pendingKey_).toString(QKeySequence::NativeText));
    }

    int &currentKey_;
    bool &dialogOpen_;
    const QString configPath_;
    int pendingKey_;
    bool listening_ = false;
    QSet<int> heldKeys_;
    QPushButton *capture_ = nullptr;
    QPushButton *ok_ = nullptr;
    QLabel *error_ = nullptr;
};
