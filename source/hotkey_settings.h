#pragma once

#include "plugin_config.h"

#include <QtGui/QFont>
#include <QtGui/QKeySequence>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QKeySequenceEdit>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

// Plug-in-owned UI. It edits one portable, single-chord shortcut and never
// modifies Houdini's shortcut table or scene data.
class HoudiniChineseHotkeyDialog final : public QDialog {
public:
    HoudiniChineseHotkeyDialog(QWidget *parent,
                               QKeySequence &currentShortcut,
                               const QString &configPath)
        : QDialog(parent), currentShortcut_(currentShortcut),
          configPath_(configPath), pendingShortcut_(currentShortcut) {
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
            "QDialog#houdini_chinese_hotkey_settings QKeySequenceEdit { color:#e6e6e6; background:#3f3f3f; border:1px solid #565656; border-radius:4px; padding:7px 16px; min-height:28px; font-size:20px; }"
            "QDialog#houdini_chinese_hotkey_settings QKeySequenceEdit:focus { border-color:#66aaff; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton { color:#e6e6e6; background:#3f3f3f; border:1px solid #565656; border-radius:4px; padding:7px 16px; min-height:28px; font-size:20px; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:hover { background:#4c4c4c; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:pressed { background:#333333; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:focus { border-color:#66aaff; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton#hotkeyAccept { border-color:#66aaff; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:disabled { background:#353535; color:#888888; border-color:#565656; }"));

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 16, 16, 16);
        layout->setSpacing(10);

        auto *instruction = new QLabel(
            QStringLiteral("点击快捷键输入框，然后按下新的组合键。"), this);
        instruction->setObjectName(QStringLiteral("hotkeyInstruction"));
        layout->addWidget(instruction);

        editor_ = new QKeySequenceEdit(currentShortcut, this);
        editor_->setObjectName(QStringLiteral("hotkeyEditor"));
        editor_->setMaximumSequenceLength(1);
        editor_->setClearButtonEnabled(true);
        layout->addWidget(editor_);

        layout->addWidget(new QLabel(
            QStringLiteral(
                "支持 F3 或 Ctrl+Shift+L 这类单段快捷键；普通按键必须带修饰键。"),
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

        connect(editor_, &QKeySequenceEdit::keySequenceChanged,
                this, [this](const QKeySequence &shortcut) {
            pendingShortcut_ = shortcut;
            validatePendingShortcut();
        });
        connect(reset, &QPushButton::clicked, this, [this] {
            editor_->setKeySequence(
                HoudiniChineseConfig::defaultToggleShortcut());
            editor_->setFocus();
        });
        connect(cancel, &QPushButton::clicked, this, [this] { reject(); });
        connect(ok_, &QPushButton::clicked, this, [this] { accept(); });

        validatePendingShortcut();
    }

protected:
    void accept() override {
        pendingShortcut_ = editor_->keySequence();
        if (!validatePendingShortcut())
            return;
        QString error;
        if (!HoudiniChineseConfig::saveToggleShortcut(
                configPath_, pendingShortcut_, &error)) {
            showError(QStringLiteral("保存失败：") + error);
            return;
        }
        currentShortcut_ = pendingShortcut_;
        QDialog::accept();
    }

private:
    bool validatePendingShortcut() {
        if (!HoudiniChineseConfig::isSupportedShortcut(pendingShortcut_)) {
            showError(QStringLiteral(
                "请输入一个有效的单段快捷键；普通按键需配合 Ctrl、Alt 或 Win。"));
            ok_->setEnabled(false);
            return false;
        }
        clearError();
        ok_->setEnabled(true);
        return true;
    }

    void clearError() {
        error_->clear();
        error_->hide();
    }

    void showError(const QString &message) {
        error_->setText(message);
        error_->show();
    }

    QKeySequence &currentShortcut_;
    const QString configPath_;
    QKeySequence pendingShortcut_;
    QKeySequenceEdit *editor_ = nullptr;
    QPushButton *ok_ = nullptr;
    QLabel *error_ = nullptr;
};
