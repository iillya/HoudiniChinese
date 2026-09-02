#pragma once

// Shared lifecycle policy for hooks injected into Houdini.
// 1. Wait for QApplication without touching Qt objects from DllMain.
// 2. Install currently resolvable hooks on the GUI thread.
// 3. Use Qt lifecycle events for objects created later.
// 4. Optionally poll for modules that load late and bypass those events.
namespace HoudiniHookLifecycle {

constexpr int kApplicationWaitAttempts = 300;
constexpr int kApplicationWaitIntervalMs = 100;
constexpr int kDeferredScanIntervalMs = 2000;
constexpr int kDeferredScanWindowMs = 60000;

// Houdini loads libRV and some Qt Quick consumers after the main UI appears.
// Keep a bounded rescan for the first minute; all installers are idempotent.
constexpr bool kEnableDeferredPolling = true;

} // namespace HoudiniHookLifecycle
