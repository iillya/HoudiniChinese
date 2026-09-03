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
        setFixedWidth(520);
        setFont(QFont(QStringLiteral("Microsoft YaHei UI"), 10));
        setStyleSheet(QStringLiteral(
            "QDialog#houdini_chinese_hotkey_settings { background:#292b2e; }"
            "QDialog#houdini_chinese_hotkey_settings QLabel { color:#d2d5d9; background:transparent; font-size:14px; }"
            "QDialog#houdini_chinese_hotkey_settings QLabel#hotkeyInstruction { color:#aeb3b9; }"
            "QDialog#houdini_chinese_hotkey_settings QLabel#hotkeyFieldLabel { color:#f1f3f5; font-weight:600; }"
            "QDialog#houdini_chinese_hotkey_settings QLabel#hotkeyHint { color:#92989f; font-size:12px; }"
            "QDialog#houdini_chinese_hotkey_settings QLabel#hotkeyError { color:#ff9f96; font-size:12px; }"
            "QDialog#houdini_chinese_hotkey_settings QKeySequenceEdit { background:transparent; border:0; }"
            "QDialog#houdini_chinese_hotkey_settings QKeySequenceEdit QLineEdit { color:#f2f4f6; background:#202225; border:1px solid #50545a; border-radius:5px; padding:7px 10px; min-height:24px; font-size:15px; selection-background-color:#3979b8; }"
            "QDialog#houdini_chinese_hotkey_settings QKeySequenceEdit QLineEdit:focus { border-color:#5b9bd5; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton { color:#d9dcdf; background:#383b3f; border:1px solid #50545a; border-radius:5px; padding:5px 14px; min-width:62px; min-height:28px; font-size:14px; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:hover { background:#45494e; border-color:#62676e; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:pressed { background:#303337; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:focus { border-color:#6ba7df; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton#hotkeyReset { color:#bcc1c6; background:transparent; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton#hotkeyAccept { color:white; background:#3979b8; border-color:#5597d2; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton#hotkeyAccept:hover { background:#4488c7; }"
            "QDialog#houdini_chinese_hotkey_settings QPushButton:disabled { background:#34373a; color:#777c82; border-color:#464a4f; }"));

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(20, 18, 20, 18);
        layout->setSpacing(10);

        auto *instruction = new QLabel(
            QStringLiteral("选择一个不会与 Houdini 常用操作冲突的按键组合。"),
            this);
        instruction->setObjectName(QStringLiteral("hotkeyInstruction"));
        layout->addWidget(instruction);

        auto *fieldLabel = new QLabel(QStringLiteral("切换快捷键"), this);
        fieldLabel->setObjectName(QStringLiteral("hotkeyFieldLabel"));
        layout->addWidget(fieldLabel);

        editor_ = new QKeySequenceEdit(currentShortcut, this);
        editor_->setObjectName(QStringLiteral("hotkeyEditor"));
        editor_->setMaximumSequenceLength(1);
        editor_->setClearButtonEnabled(true);
        layout->addWidget(editor_);

        auto *hint = new QLabel(
            QStringLiteral("可用 F1–F24，或 Ctrl / Alt / Win + 普通按键。"),
            this);
        hint->setObjectName(QStringLiteral("hotkeyHint"));
        layout->addWidget(hint);

        error_ = new QLabel(this);
        error_->setObjectName(QStringLiteral("hotkeyError"));
        error_->setWordWrap(true);
        error_->hide();
        layout->addWidget(error_);

        auto *buttons = new QHBoxLayout;
        buttons->setSpacing(8);
        layout->addLayout(buttons);
        auto *reset = new QPushButton(QStringLiteral("恢复默认"), this);
        reset->setObjectName(QStringLiteral("hotkeyReset"));
        auto *cancel = new QPushButton(QStringLiteral("取消"), this);
        ok_ = new QPushButton(QStringLiteral("保存"), this);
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
