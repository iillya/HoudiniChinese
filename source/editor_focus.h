#pragma once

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
