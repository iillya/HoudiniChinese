#pragma once

#include "hook_catalog.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <unordered_map>

namespace HoudiniChineseHooks {

struct HookCounters final {
    std::atomic<std::uint64_t> calls{0};
    std::atomic<std::uint64_t> translated{0};
    std::atomic<std::uint64_t> lookupMisses{0};
    std::atomic<std::uint64_t> protectedText{0};
};

struct HookRecord final {
    std::uintptr_t module = 0;
    std::uintptr_t target = 0; // Raw export only, never a Detours trampoline.
    bool modulePresent = false;
    bool targetChanged = false;
    bool incompleteDiagnostics = false;
    bool inlinePatched = false;
    bool virtualPatched = false;
    bool importRegistered = false;
    bool retryLimited = false;
    unsigned attempts = 0;
    std::uint32_t lastError = 0;
    const char *errorStage = "";
    std::unordered_map<std::uintptr_t, std::size_t> importerSlots;
    HookCounters counters;

    std::size_t importSlots() const noexcept {
        std::size_t result = 0;
        for (const auto &entry : importerSlots)
            result += entry.second;
        return result;
    }
    const char *state() const noexcept {
        if (targetChanged)
            return "target_changed_requires_restart";
        if (!modulePresent)
            return "waiting_for_module";
        if (counters.calls.load(std::memory_order_relaxed))
            return "observed";
        if (inlinePatched || virtualPatched || importSlots())
            return "patched_not_observed";
        if (importRegistered)
            return "import_registered_not_patched";
        if (!target)
            return "symbol_missing";
        if (lastError)
            return "installation_failed";
        return "resolved_not_patched";
    }
};

// Installation metadata is owned by the GUI thread. Rendering touches only
// fixed-address atomic counters, and only during explicit diagnostic sessions.
class HookRegistry final {
  public:
    HookRecord &record(HookId id) noexcept { return records_[index(id)]; }
    const HookRecord &record(HookId id) const noexcept { return records_[index(id)]; }
    std::uint64_t generation() const noexcept { return generation_; }
    void enableObservation(bool enabled) noexcept {
        observing_.store(enabled, std::memory_order_release);
    }
    bool observing() const noexcept {
        return observing_.load(std::memory_order_acquire);
    }
    void resolve(HookId id, std::uintptr_t module, std::uintptr_t target) {
        HookRecord &entry = record(id);
        entry.modulePresent = module != 0;
        if (entry.target && module &&
            (entry.module != module || entry.target != target)) {
            entry.targetChanged = true;
            return;
        }
        if (entry.target || !target)
            return;
        entry.module = module;
        entry.target = target;
        ++generation_;
    }
    template <typename Callback>
    void forTarget(const void *target, Callback callback) {
        if (!target)
            return;
        for (auto &entry : records_)
            if (entry.target == reinterpret_cast<std::uintptr_t>(target))
                callback(entry);
    }
    void beginInline(const void *target) {
        forTarget(target, [](HookRecord &entry) { ++entry.attempts; });
    }
    void inlineResult(const void *target, bool success, std::uint32_t error) {
        forTarget(target, [=](HookRecord &entry) {
            entry.inlinePatched = entry.inlinePatched || success;
            entry.lastError = error;
            entry.errorStage = success ? "" : "inline";
        });
    }
    void retryLimited(const void *target) {
        forTarget(target, [](HookRecord &entry) { entry.retryLimited = true; });
    }
    void registerImport(const void *target) {
        forTarget(target, [this](HookRecord &entry) {
            if (!entry.importRegistered) {
                entry.importRegistered = true;
                ++generation_;
            }
        });
    }
    void importResult(const void *target, std::uintptr_t importer,
                      std::size_t slots, std::uint32_t error) noexcept {
        registerImport(target);
        forTarget(target, [=](HookRecord &entry) {
            if (slots) {
                try { entry.importerSlots[importer] = slots; }
                catch (...) { entry.incompleteDiagnostics = true; }
            }
            else
                entry.importerSlots.erase(importer);
            if (error) {
                entry.lastError = error;
                entry.errorStage = "import";
            }
        });
    }
    void virtualResult(const void *target, bool success) {
        forTarget(target, [=](HookRecord &entry) {
            entry.virtualPatched = entry.virtualPatched || success;
        });
    }
    template <typename Predicate>
    void forgetAbsentImporters(Predicate present) {
        for (auto &entry : records_)
            for (auto it = entry.importerSlots.begin(); it != entry.importerSlots.end();)
                if (!present(it->first))
                    it = entry.importerSlots.erase(it);
                else
                    ++it;
    }

  private:
    static std::size_t index(HookId id) noexcept { return static_cast<std::size_t>(id); }
    std::array<HookRecord, kHookCount> records_{};
    std::uint64_t generation_ = 0;
    std::atomic<bool> observing_{false};
};

inline thread_local HookCounters *activeHookCounters = nullptr;

class HookObservation final {
  public:
    HookObservation(HookRegistry &registry, HookId id) noexcept
        : previous_(activeHookCounters), enabled_(registry.observing()) {
        if (enabled_) {
            activeHookCounters = &registry.record(id).counters;
            activeHookCounters->calls.fetch_add(1, std::memory_order_relaxed);
        } else if (previous_) activeHookCounters = nullptr;
    }
    ~HookObservation() { if (enabled_ || previous_) activeHookCounters = previous_; }
    HookObservation(const HookObservation &) = delete;
    HookObservation &operator=(const HookObservation &) = delete;

  private:
    HookCounters *previous_;
    bool enabled_;
};

enum class TranslationOutcome { Translated, LookupMiss, Protected };
inline void noteTranslationOutcome(TranslationOutcome outcome) noexcept {
    if (!activeHookCounters)
        return;
    switch (outcome) {
    case TranslationOutcome::Translated:
        activeHookCounters->translated.fetch_add(1, std::memory_order_relaxed); break;
    case TranslationOutcome::LookupMiss:
        activeHookCounters->lookupMisses.fetch_add(1, std::memory_order_relaxed); break;
    case TranslationOutcome::Protected:
        activeHookCounters->protectedText.fetch_add(1, std::memory_order_relaxed); break;
    }
}

} // namespace HoudiniChineseHooks
