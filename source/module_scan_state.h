#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace HoudiniChineseHooks {

struct ModuleKey final {
    std::uintptr_t base = 0;
    std::uint32_t size = 0;
    std::uint32_t timestamp = 0;

    bool operator==(const ModuleKey &other) const noexcept {
        return base == other.base && size == other.size &&
               timestamp == other.timestamp;
    }
};

struct ModuleKeyHash final {
    std::size_t operator()(const ModuleKey &key) const noexcept {
        std::size_t value = std::hash<std::uintptr_t>{}(key.base);
        combine(value, std::hash<std::uint32_t>{}(key.size));
        combine(value, std::hash<std::uint32_t>{}(key.timestamp));
        return value;
    }

  private:
    static void combine(std::size_t &value, std::size_t part) noexcept {
        value ^= part + std::size_t{0x9e3779b9U} + (value << 6) + (value >> 2);
    }
};

// GUI-thread state only; this class neither examines modules nor installs hooks.
// Generations increase when the registry gains an import-hook target. A failed
// scan remains pending for that generation, without suppressing a newer one.
class ModuleScanState final {
  public:
    static constexpr std::uint64_t kInitialRetryDelayMs = 5000;
    static constexpr std::uint64_t kMaxRetryDelayMs = 60000;

    bool needsScan(const ModuleKey &key, std::uint64_t generation,
                   std::uint64_t now) const {
        const auto found = entries_.find(key);
        if (found == entries_.end())
            return true;
        const Entry &entry = found->second;
        if (entry.hasCompleted && entry.completedGeneration >= generation)
            return false;
        return !entry.hasAttempted || entry.attemptedGeneration != generation ||
               now >= entry.nextAttempt;
    }

    void recordResult(const ModuleKey &key, std::uint64_t generation,
                      bool success, std::uint64_t now) {
        Entry &entry = entries_[key];
        // An old result must not invalidate a successful newer scan.
        if (entry.hasCompleted && entry.completedGeneration >= generation)
            return;
        if (success) {
            entry.hasCompleted = true;
            entry.completedGeneration = generation;
            entry.hasAttempted = false;
            entry.retryDelay = 0;
            entry.nextAttempt = 0;
            return;
        }

        if (!entry.hasAttempted || entry.attemptedGeneration != generation) {
            entry.retryDelay = kInitialRetryDelayMs;
        } else if (entry.retryDelay >= kMaxRetryDelayMs / 2) {
            entry.retryDelay = kMaxRetryDelayMs;
        } else {
            entry.retryDelay *= 2;
        }
        entry.hasAttempted = true;
        entry.attemptedGeneration = generation;
        const std::uint64_t maximum =
            (std::numeric_limits<std::uint64_t>::max)();
        entry.nextAttempt = now > maximum - entry.retryDelay
                                ? maximum
                                : now + entry.retryDelay;
    }

    // Supply a complete, successful module snapshot. An enumeration failure is
    // not an empty snapshot: the caller must preserve state in that case.
    template <typename Iterator>
    void reconcile(Iterator first, Iterator last) {
        const std::unordered_set<ModuleKey, ModuleKeyHash> current(first, last);
        for (auto iterator = entries_.begin(); iterator != entries_.end();) {
            if (current.find(iterator->first) == current.end())
                iterator = entries_.erase(iterator);
            else
                ++iterator;
        }
    }

    void reconcile(const std::vector<ModuleKey> &snapshot) {
        reconcile(snapshot.begin(), snapshot.end());
    }

    std::size_t size() const noexcept { return entries_.size(); }

  private:
    struct Entry final {
        std::uint64_t completedGeneration = 0;
        std::uint64_t attemptedGeneration = 0;
        std::uint64_t nextAttempt = 0;
        std::uint64_t retryDelay = 0;
        bool hasCompleted = false;
        bool hasAttempted = false;
    };

    // Size/timestamp detect replacement at the same base. Polling cannot detect
    // an unload/reload entirely between snapshots when all three fields match.
    // Observing the module absent in a snapshot does discard its completed state.
    std::unordered_map<ModuleKey, Entry, ModuleKeyHash> entries_;
};

} // namespace HoudiniChineseHooks
