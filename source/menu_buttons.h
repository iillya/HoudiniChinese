#pragma once

#include <QtCore/QPointer>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>
#include <QtGui/QMouseEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QFrame>
#include <array>
#include <functional>
#include <utility>

namespace HoudiniChineseButtons {

enum class Action { ToggleLanguage, EditShortcut, OpenAuthor };

// Qt owns the left-click gesture, mouse grab, hover and cancellation. The
// secondary action is local to this button, never a host-wide mouse filter.
class Button final : public QToolButton {
  public:
    explicit Button(QWidget *parent) : QToolButton(parent) {
        setAutoRaise(false);
        setAutoRepeat(false);
        setToolButtonStyle(Qt::ToolButtonTextOnly);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
    }
    std::function<void()> secondaryAction;

  protected:
    void mousePressEvent(QMouseEvent *event) override {
        secondaryPressed_ = event->button() == Qt::RightButton &&
                            event->buttons() == Qt::RightButton;
        if (secondaryPressed_) {
            event->accept();
            return;
        }
        QToolButton::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        const bool activate = secondaryPressed_ &&
                              event->button() == Qt::RightButton &&
                              event->buttons() == Qt::NoButton &&
                              rect().contains(event->position().toPoint());
        secondaryPressed_ = false;
        if (event->button() == Qt::RightButton) {
            event->accept();
            if (activate && secondaryAction)
                secondaryAction();
            return;
        }
        QToolButton::mouseReleaseEvent(event);
    }
    bool event(QEvent *event) override {
        if (event->type() == QEvent::Hide ||
            event->type() == QEvent::UngrabMouse ||
            event->type() == QEvent::WindowDeactivate)
            secondaryPressed_ = false;
        return QToolButton::event(event);
    }

  private:
    bool secondaryPressed_ = false;
};

// One native Qt child hosts both standard buttons over the measured empty
// region. Native controls only supply geometry and are never modified.
class Pair final : public QObject {
  public:
    using Handler = std::function<void(Action)>;
    using Locator = std::function<QRect()>;
    Pair(QWidget *parent, Handler handler, Locator locator)
        : QObject(parent), parent_(parent), handler_(std::move(handler)),
          locator_(std::move(locator)) {
        container_ = new QFrame(parent);
        container_->setObjectName(QStringLiteral("houdini_chinese_button_bar"));
        container_->setAttribute(Qt::WA_DontCreateNativeAncestors);
        container_->setAttribute(Qt::WA_NativeWindow);
        container_->setFocusPolicy(Qt::NoFocus);
        // One scoped style for both controls. Explicit margins prevent the
        // host's generic QToolButton style from adding a second inset.
        container_->setStyleSheet(QStringLiteral(
            "QFrame#houdini_chinese_button_bar {"
            "background:#373737; border:none; margin:0px; padding:0px; }"
            "QFrame#houdini_chinese_button_bar QToolButton {"
            "background:#444444; color:#c8c8c8; border:1px solid #292929;"
            "border-radius:4px; margin:0px; padding:0px 10px; }"
            "QFrame#houdini_chinese_button_bar QToolButton:checked {"
            "background:#4a4f59; border-color:#606773; }"
            "QFrame#houdini_chinese_button_bar QToolButton:hover {"
            "background:#535353; border-color:#737373; color:#eeeeee; }"
            "QFrame#houdini_chinese_button_bar QToolButton:pressed {"
            "background:#303030; border-color:#777777; color:#eeeeee; }"
            "QFrame#houdini_chinese_button_bar QToolButton:disabled {"
            "background:#3b3b3b; border-color:#303030; color:#808080; }"));
        auto *layout = new QHBoxLayout(container_);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        for (size_t i = 0; i < buttons_.size(); ++i) {
            const bool language = i == 0;
            auto *button = new Button(container_);
            buttons_[i] = button;
            button->setObjectName(language
                ? QStringLiteral("houdini_chinese_language_button")
                : QStringLiteral("houdini_chinese_author_button"));
            button->setText(language ? QStringLiteral("中/英")
                : QStringLiteral("Bilibili 神说要凑数汉化"));
            button->setAccessibleName(language ? QStringLiteral("切换中英文")
                                              : QStringLiteral("作者主页"));
            button->setCheckable(language);
            button->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
            connect(button, &QToolButton::clicked, this, [this, language] {
                queue(language ? Action::ToggleLanguage : Action::OpenAuthor);
            });
            if (language)
                button->secondaryAction = [this] { queue(Action::EditShortcut); };
            layout->addWidget(button);
        }
        parent->installEventFilter(this);
        timer_ = new QTimer(this);
        timer_->setInterval(500);
        connect(timer_, &QTimer::timeout, this, [this] { refresh(); });
        timer_->start();
        scheduleRefresh();
        updateState();
    }
    ~Pair() override { delete container_.data(); }

    void setState(bool enabled, bool available, const QString &shortcut) {
        if (enabled_ == enabled && available_ == available && shortcut_ == shortcut)
            return;
        enabled_ = enabled;
        available_ = available;
        shortcut_ = shortcut;
        updateState();
    }
    void refresh() {
        if (!parent_ || !container_)
            return;
        if (!parent_->isVisible() || parent_->isMinimized()) {
            container_->hide();
            return;
        }
        // Avoid probing native layouts while Houdini is running a menu/modal
        // interaction. Existing geometry remains valid unless resize hid it.
        if (QApplication::activePopupWidget() || QApplication::activeModalWidget())
            return;
        const QRect space = locator_();
        const int height = space.height();
        const int width = container_->layout()->sizeHint().width();
        if (height < 16 || space.width() < width ||
            !parent_->rect().contains(space)) {
            container_->hide();
            return;
        }
        const QRect target(space.x(), space.y(), width, height);
        if (container_->geometry() != target)
            container_->setGeometry(target);
        if (!container_->isVisible()) {
            container_->show();
            container_->raise();
        }
    }

  protected:
    bool eventFilter(QObject *, QEvent *event) override {
        switch (event->type()) {
        case QEvent::Resize:
        case QEvent::Hide:
        case QEvent::WindowStateChange:
            if (container_)
                container_->hide();
            scheduleRefresh();
            break;
        case QEvent::Show:
        case QEvent::FontChange:
        case QEvent::StyleChange:
        case QEvent::ScreenChangeInternal:
            scheduleRefresh();
            break;
        default:
            break;
        }
        return false;
    }

  private:
    QPointer<QWidget> parent_;
    QPointer<QFrame> container_;
    std::array<QPointer<Button>, 2> buttons_{};
    QTimer *timer_ = nullptr;
    Handler handler_;
    Locator locator_;
    bool pending_ = false;
    bool enabled_ = true;
    bool available_ = false;
    QString shortcut_;

    void scheduleRefresh() {
        if (pending_)
            return;
        pending_ = true;
        QTimer::singleShot(0, this, [this] { pending_ = false; refresh(); });
    }
    void queue(Action action) {
        QTimer::singleShot(0, this, [this, action] {
            if (parent_ && parent_->isVisible() && container_ &&
                container_->isVisible() && !QApplication::activeModalWidget() &&
                (action == Action::OpenAuthor || available_)) {
                handler_(action);
            } else {
                // A resize, dictionary failure or modal can invalidate a click
                // before its deferred action runs. Restore the checked state.
                updateState();
            }
        });
    }
    void updateState() {
        if (auto *button = buttons_[0].data()) {
            const QSignalBlocker blocker(button);
            button->setChecked(enabled_ && available_);
            button->setEnabled(available_);
            button->setToolTip(available_
                ? QStringLiteral("当前：%1\n左键切换中英文（%2）\n右键设置快捷键")
                    .arg(enabled_ ? QStringLiteral("中文") : QStringLiteral("英文"), shortcut_)
                : QStringLiteral("中文词典未就绪"));
        }
        if (auto *button = buttons_[1].data())
            button->setToolTip(QStringLiteral("打开作者的 Bilibili 主页"));
    }
};

} // namespace HoudiniChineseButtons
