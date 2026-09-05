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
constexpr int kSteadyScanIntervalMs = 15000;

// Houdini loads libRV and some Qt Quick consumers after the main UI appears.
// Scan promptly during startup, then at a lower rate for the entire session.
// Only new modules, new registrations and failed import scans are repatched.
constexpr bool kEnableDeferredPolling = true;

} // namespace HoudiniHookLifecycle
