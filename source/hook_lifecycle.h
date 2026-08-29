#pragma once

// Shared lifecycle policy for hooks injected into Houdini.
// 1. Wait for QApplication without touching Qt objects from DllMain.
// 2. Install currently resolvable hooks on the GUI thread.
// 3. Use Qt lifecycle events for objects created later.
// 4. Optionally poll for modules that load late and bypass those events.
namespace HoudiniHookLifecycle {

constexpr int kApplicationWaitAttempts = 3000;
constexpr int kApplicationWaitIntervalMs = 100;
constexpr int kDeferredScanIntervalMs = 2000;
constexpr int kDeferredScanWindowMs = 60000;

// Phase 3 compatibility fallback. Disabled by default because the initial
// GUI-thread installation and Qt lifecycle events cover normal Houdini use.
// Enable only for a Houdini version or plug-in that loads UI modules late while
// bypassing the relevant Qt events. The fallback code is intentionally kept.
constexpr bool kEnableDeferredPolling = false;

} // namespace HoudiniHookLifecycle
