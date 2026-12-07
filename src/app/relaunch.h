// Bringing a window back after its app is gone (closed, crashed, a Windows Update reboot): what exactly
// to start so that window — not just "the app" — comes back, remembered while the window was there.
//   - Browsers set a relaunch command on each window (with its profile): that, plus "new window", since
//     starting a browser whose profile already has a window would only bring that window forward.
//   - Store apps (new Outlook, Claude, …) can't be started from their exe: they are activated by their
//     app id, read from the process or, for entries saved before this existed, from the package manifest.
//   - File Explorer: the folder the window showed. Other apps: their command line (with the document
//     they were started with), unless it is a COM/automation start that would open nothing.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace wp {

struct LaunchInfo {
    std::wstring command;  // full command line, empty: just the exe
    std::wstring aumid;    // packaged app id (AppUserModelID), empty for ordinary desktop apps
};

// Read from a window that is still there (cheap: a property store, the process's command line, and for
// File Explorer one pass over the shell windows).
LaunchInfo CaptureLaunch(HWND hwnd, DWORD pid, const std::wstring& exePath);

// Starts it. Returns false if nothing could be started.
bool LaunchWindow(const std::wstring& exePath, const LaunchInfo& info);

// A browser opens one window per start (with "new window"): a pile with two of its windows starts it twice.
bool IsBrowser(const std::wstring& exePath);

// Chromium browsers (Chrome, Edge, Whale, Brave, …): their tabs live only in the browser. A window that is
// gone (a reboot closed the browser) comes back with its tabs only from the browser's own last session.
bool IsChromiumBrowser(const std::wstring& exePath);
// "<exe>|<profile>", lower case: which browser profile a window (its remembered launch command) belongs to.
std::wstring BrowserProfileKey(const std::wstring& exePath, const LaunchInfo& info);
// Some process of this exact browser is running (one process holds every profile's windows).
bool BrowserRunning(const std::wstring& exePath);
// Starts the browser (not running) with that profile's last session restored: every window it had, with
// its tabs. A running browser ignores this, so it is only worth it when BrowserRunning is false.
bool RestoreBrowserSession(const std::wstring& exePath, const LaunchInfo& info);
// What the profile does when the browser starts ("On startup" in its settings), read from its Preferences.
enum class BrowserStartup { Unknown, Restores, Other };
BrowserStartup BrowserStartupSetting(const std::wstring& exePath, const LaunchInfo& info);
// A new window of that profile with these tabs (the addresses the Sideck extension remembered for a window).
// False when none of them can be passed (not web pages) or it couldn't start.
bool LaunchBrowserTabs(const std::wstring& exePath, const LaunchInfo& info, const std::vector<std::wstring>& urls);
// Opens that profile's "On startup" settings page.
bool OpenBrowserStartupSettings(const std::wstring& exePath, const LaunchInfo& info);

// A Store app's id from its exe path (…\WindowsApps\<package>\…): read from the manifest of the package as
// installed now (the version folder in a saved path is gone once the app has updated).
std::wstring PackagedAppId(const std::wstring& exePath);

// Which app an exe path is, for "same app?" checks: the lower-case path, except for Store apps, whose
// path changes with every update — those are their package family plus the exe inside the package.
std::wstring AppKey(const std::wstring& exePath);

}  // namespace wp
