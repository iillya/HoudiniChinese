#pragma once

// ---------------------------------------------------------------------------
// editor focus
// ---------------------------------------------------------------------------
#include <QtCore/QPointer>
#include <QtWidgets/QWidget>
#include <atomic>

namespace HoudiniChineseEditors {

// GUI-thread ownership plus a render-thread-safe fast guard. QWidget clears
// QPointer before QEvent::Destroy, so release the guard through destroyed(),
// not by comparing the already-cleared QPointer in an event filter.
class Focus final {
  public:
    ~Focus() { QObject::disconnect(destroyed_); }
    Focus() = default;
    Focus(const Focus &) = delete;
    Focus &operator=(const Focus &) = delete;

    bool active() const noexcept { return active_.load(std::memory_order_acquire); }
    QWidget *widget() const noexcept { return widget_.data(); } // GUI thread only

    void set(QWidget *widget) {
        if (widget_ == widget)
            return;
        QObject::disconnect(destroyed_);
        widget_ = widget;
        if (widget) {
            destroyed_ = QObject::connect(widget, &QObject::destroyed, [this] {
                widget_ = nullptr;
                active_.store(false, std::memory_order_release);
            });
        }
        active_.store(widget != nullptr, std::memory_order_release);
    }

    void clearIf(QWidget *widget) {
        if (widget_.data() == widget)
            set(nullptr);
    }

  private:
    QPointer<QWidget> widget_;
    QMetaObject::Connection destroyed_;
    std::atomic_bool active_{false};
};

} // namespace HoudiniChineseEditors

// ---------------------------------------------------------------------------
// shortcut events
// ---------------------------------------------------------------------------
#include <QtCore/QEvent>
#include <QtCore/QSet>
#include <QtGui/QKeyEvent>
#include <QtGui/QKeySequence>

namespace HoudiniChineseShortcut {

struct Result final {
    bool consumed = false;
    bool activate = false;
};

// GUI-thread state shared by the application's shortcut event filter. Reserve
// the combination before Qt dispatches QShortcut, then own its press/release
// pair even if a modal dialog opens or the configured combination changes.
class State final {
  public:
    Result handle(QEvent *event, const QKeySequence &configured, bool blocked) {
        const QEvent::Type type = event->type();
        if (type == QEvent::ApplicationDeactivate) {
            // A physical release can reach a different application after the
            // user switches away. Do not retain that key into the next visit.
            heldKeys_.clear();
            return {};
        }
        if (type != QEvent::ShortcutOverride && type != QEvent::KeyPress &&
            type != QEvent::KeyRelease)
            return {};

        auto *key = static_cast<QKeyEvent *>(event);
        const int code = key->key();
        const bool held = heldKeys_.contains(code);
        if (type == QEvent::KeyRelease) {
            if (!held)
                return {};
            // Qt may pair an autorepeat release with the next repeat press.
            // Only the physical release relinquishes ownership.
            if (!key->isAutoRepeat())
                heldKeys_.remove(code);
            event->accept();
            return {true, false};
        }

        const bool matches = configured.count() == 1 &&
                             key->keyCombination() == configured[0];
        if (!held && (blocked || !matches))
            return {};

        event->accept();
        if (type == QEvent::ShortcutOverride)
            return {true, false};

        heldKeys_.insert(code);
        return {true, !held && !key->isAutoRepeat()};
    }

  private:
    QSet<int> heldKeys_;
};

} // namespace HoudiniChineseShortcut
