// Browser link: Sideck ↔ the "Sideck for Chrome" extension (extension/), through WindowPilesHost.exe.
//
//   extension ──native messaging (stdin/stdout)──▶ WindowPilesHost.exe ──WM_COPYDATA──▶ Sideck's main window
//   extension ◀──────────────────────────────────── WindowPilesHost.exe ◀──WM_COPYDATA── Sideck
//
// Chrome starts one host per browser profile that has the extension, and keeps it while the extension is
// connected. The host finds Sideck by its main window class and says hello with the browser's exe path (its
// parent process), so Sideck knows whose windows the messages are about. Messages are the extension's JSON,
// passed through untouched (UTF-8). Sideck answers to the host's message window (WM_COPYDATA's wParam).
#pragma once

#include <windows.h>

namespace wp::browser {

// The native messaging host's name (registry key and manifest "name").
constexpr wchar_t kHostName[] = L"com.oliveworks.sideck";
// The extension's ID, fixed by the "key" in extension/manifest.json (a store build adds its own ID).
constexpr wchar_t kExtensionId[] = L"iogaobgcpfplcmhdpddjhffdnhigcijb";
constexpr wchar_t kHostExe[] = L"WindowPilesHost.exe";
// Sideck's main window (app/app.h kMainWindowClass).
constexpr wchar_t kSideckClass[] = L"WindowPilesMain";

// WM_COPYDATA dwData
constexpr ULONG_PTR kTagMask = 0xFFFFFF00;
constexpr ULONG_PTR kTag = 0x53444B00;          // "SDK"
constexpr ULONG_PTR kHello = kTag | 1;          // host → Sideck: a profile linked; data: the browser's exe path (UTF-8)
constexpr ULONG_PTR kMessage = kTag | 2;        // either way: one JSON message
constexpr ULONG_PTR kBye = kTag | 3;            // host → Sideck: the extension went away

}  // namespace wp::browser
