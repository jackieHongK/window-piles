// Sideck for Chrome: the browser half of Sideck's browser link.
//
// Sideck (the Windows app) folds windows into piles by hiding them. Three things only the browser can do:
//   1. A link opened from another app (KakaoTalk, Slack, mail) lands in the browser's last used window, and the
//      browser shows that window — out of its folded pile. Sideck tells us when that window is a folded one, and
//      the new tab moves to a window of its own ("detach"); Sideck puts the folded window away again.
//   2. A folded window's tabs keep their memory. Sideck asks us to discard them ("discard"): they stay in the tab
//      strip and load again when clicked, like Chrome's own Memory Saver.
//   3. A window's tabs exist only in the browser. We keep Sideck up to date with each window's tab addresses
//      ("windows"), so after a reboot Sideck can reopen exactly that window, with its tabs, into its pile.
//
// The link is Chrome's native messaging: WindowPilesHost.exe (registered by Sideck) relays between this
// extension and the running Sideck. Nothing leaves the PC; tab addresses are kept only in Sideck's piles.json.

const HOST = "com.oliveworks.sideck";
const MAX_TABS = 100;  // per window, for the reopen list

let port = null;
let syncTimer = null;

function connect() {
  if (port) return;
  try {
    port = chrome.runtime.connectNative(HOST);
  } catch (e) {
    port = null;
    return;
  }
  port.onMessage.addListener(onMessage);
  port.onDisconnect.addListener(() => {
    void chrome.runtime.lastError;  // host not installed (Sideck never ran) or it quit: the alarm retries
    port = null;
  });
  post({ t: "hello", v: chrome.runtime.getManifest().version });
  syncSoon(0);
}

function post(msg) {
  if (!port) return;
  try {
    port.postMessage(msg);
  } catch (e) {
    port = null;
  }
}

// Every window with its active tab's title (Sideck matches it to the window's title bar) and its tab addresses.
async function windowsNow() {
  const wins = await chrome.windows.getAll({ populate: true, windowTypes: ["normal"] });
  return wins
    .filter((w) => !w.incognito)
    .map((w) => {
      const tabs = w.tabs || [];
      const active = tabs.find((t) => t.active);
      return {
        id: w.id,
        focused: !!w.focused,
        title: (active && active.title) || "",
        url: (active && (active.url || active.pendingUrl)) || "",
        tabs: tabs
          .map((t) => t.url || t.pendingUrl || "")
          .filter((u) => /^(https?|file):/i.test(u))
          .slice(0, MAX_TABS),
      };
    });
}

function syncSoon(delay = 800) {
  if (syncTimer) clearTimeout(syncTimer);
  syncTimer = setTimeout(async () => {
    syncTimer = null;
    if (!port) return;
    try {
      post({ t: "windows", list: await windowsNow() });
    } catch (e) {}
  }, delay);
}

async function discardWindow(win) {
  let tabs = [];
  try {
    tabs = await chrome.tabs.query({ windowId: win });
  } catch (e) {
    return;
  }
  for (const t of tabs) {
    // The tab on show (in the preview), one playing sound, one a page asked to keep: left alone.
    if (t.active || t.discarded || t.audible || t.autoDiscardable === false) continue;
    if (!/^https?:/i.test(t.url || "")) continue;
    try {
      await chrome.tabs.discard(t.id);
    } catch (e) {}
  }
}

async function detach(tabId, from) {
  try {
    const w = await chrome.windows.create({ tabId, focused: true });
    post({ t: "detached", tab: tabId, from, win: w.id });
  } catch (e) {
    post({ t: "detached", tab: tabId, from, win: -1 });
  }
  syncSoon();
}

function onMessage(msg) {
  if (!msg || typeof msg !== "object") return;
  if (msg.t === "sync") syncSoon(0);
  else if (msg.t === "discard" && Number.isInteger(msg.win)) discardWindow(msg.win);
  else if (msg.t === "detach" && Number.isInteger(msg.tab)) detach(msg.tab, msg.from);
}

// 1. A tab no other tab opened, for a web address: maybe a link from another app. Sideck decides (only when it
//    landed in a folded window).
chrome.tabs.onCreated.addListener((tab) => {
  const url = tab.pendingUrl || tab.url || "";
  if (tab.openerTabId === undefined && /^https?:/i.test(url)) post({ t: "tab", win: tab.windowId, tab: tab.id });
  syncSoon();
});

// Which window is in front: Sideck pairs it with the window Windows has in front (the sure way to match).
chrome.windows.onFocusChanged.addListener((win) => {
  if (win !== chrome.windows.WINDOW_ID_NONE) post({ t: "focus", win });
  syncSoon();
});

chrome.tabs.onUpdated.addListener((id, change) => {
  if (change.url !== undefined || change.title !== undefined) syncSoon();
});
for (const ev of [
  chrome.tabs.onRemoved,
  chrome.tabs.onMoved,
  chrome.tabs.onAttached,
  chrome.tabs.onDetached,
  chrome.tabs.onActivated,
  chrome.windows.onCreated,
  chrome.windows.onRemoved,
])
  ev.addListener(() => syncSoon());

// The service worker can be stopped while there is no link (Sideck not installed yet); this brings it back.
chrome.alarms.create("sideck-link", { periodInMinutes: 1 });
chrome.alarms.onAlarm.addListener(() => connect());
chrome.runtime.onStartup.addListener(() => connect());
chrome.runtime.onInstalled.addListener(() => connect());
connect();
