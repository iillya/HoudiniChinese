#pragma once

#include <QtCore/QHashFunctions>
#include <QtCore/QString>

#include <array>
#include <cstddef>
#include <utility>

// Small per-thread cache for the immutable runtime dictionary. It caches both
// hits and misses so repeated paint/measurement calls do not redo exact,
// mnemonic and placeholder matching. Direct mapping keeps the hot path free of
// locks and allocations after a slot has warmed up.
namespace HoudiniChineseLookupCache {

// Long help documents and transient editor buffers may also reach the paint
// hooks. Translate them normally without retaining arbitrarily large strings
// in every render thread's cache.
constexpr qsizetype kMaximumCachedTextLength = 4096;

template <std::size_t SlotCount = 256> class DirectMapped final {
    static_assert(SlotCount > 0 && (SlotCount & (SlotCount - 1)) == 0,
                  "SlotCount must be a power of two");

  public:
    template <typename Resolver>
    QString lookup(const QString &source, Resolver &&resolver) {
        if (source.size() > kMaximumCachedTextLength)
            return std::forward<Resolver>(resolver)();
        const std::size_t hash = qHash(source);
        Entry &entry = entries_[hash & (SlotCount - 1)];
        if (entry.valid && entry.hash == hash && entry.source == source)
            return entry.translation;

        QString translation = std::forward<Resolver>(resolver)();
        if (translation.size() > kMaximumCachedTextLength)
            return translation;
        entry.hash = hash;
        // QString::fromRawData() can wrap borrowed storage. Copies alone do
        // not take ownership, so explicitly copy before retaining either text.
        entry.source = QString(source.constData(), source.size());
        entry.translation = QString(translation.constData(), translation.size());
        entry.valid = true;
        return translation;
    }

    void clear() noexcept {
        for (Entry &entry : entries_)
            entry = Entry{};
    }

  private:
    struct Entry final {
        std::size_t hash = 0;
        QString source;
        QString translation;
        bool valid = false;
    };

    std::array<Entry, SlotCount> entries_{};
};

} // namespace HoudiniChineseLookupCache
