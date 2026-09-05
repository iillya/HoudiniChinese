#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace HoudiniChineseHooks {

// Only hook installation touches this policy, on the GUI thread. Missing
// modules/exports never consume an attempt. A failed target gets a bounded
// retry after startup has progressed, rather than suspending all host threads
// again on every module scan for a full minute.
class RetryPolicy final {
  public:
    static constexpr unsigned kMaxAttempts = 3;
    static constexpr std::uint64_t kRetryDelayMs = 10000;

    bool begin(const void *target, std::uint64_t now) {
        if (!target)
            return false;
        auto &entry = attempts_[target];
        if (entry.count >= kMaxAttempts || (entry.count && now < entry.next))
            return false;
        ++entry.count;
        entry.next = now + kRetryDelayMs;
        return true;
    }

    unsigned attempts(const void *target) const {
        const auto found = attempts_.find(target);
        return found == attempts_.end() ? 0 : found->second.count;
    }

  private:
    struct Attempt { unsigned count = 0; std::uint64_t next = 0; };
    std::unordered_map<const void *, Attempt> attempts_;
};

} // namespace HoudiniChineseHooks
