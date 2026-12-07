// WindowPilesHost.exe: the native messaging host of the "Sideck for Chrome" extension (app/browser_protocol.h).
// Chrome starts it (hidden, through cmd.exe) with the extension's messages on stdin — each a 4-byte length and
// that much UTF-8 JSON — and reads the answers from stdout the same way. It relays both ways to the running
// Sideck and holds no state of its own. While Sideck isn't running, messages are dropped; once it appears (or
// starts again), the host says hello and asks the extension for its windows again.
#include <windows.h>
#include <tlhelp32.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <string>
#include <thread>

#include "app/browser_protocol.h"

namespace {

using namespace wp::browser;

constexpr UINT WM_HOST_EOF = WM_APP + 1;
constexpr UINT_PTR kTimerFind = 1;
constexpr uint32_t kMaxMessage = 64u << 20;

HANDLE g_in = nullptr, g_out = nullptr;
HWND g_wnd = nullptr;
std::atomic<HWND> g_sideck{nullptr};  // set once it has had our hello
std::string g_browserExe;             // UTF-8

std::string Utf8(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring ExePath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return {};
    wchar_t buf[MAX_PATH * 2];
    DWORD n = ARRAYSIZE(buf);
    std::wstring out = QueryFullProcessImageNameW(h, 0, buf, &n) ? std::wstring(buf, n) : std::wstring();
    CloseHandle(h);
    return out;
}

// The browser that started us: our parent, past the cmd.exe Chrome starts hosts through.
std::wstring BrowserExe() {
    std::map<DWORD, DWORD> parent;
    std::map<DWORD, std::wstring> name;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return {};
    PROCESSENTRY32W pe{sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        parent[pe.th32ProcessID] = pe.th32ParentProcessID;
        name[pe.th32ProcessID] = pe.szExeFile;
    }
    CloseHandle(snap);
    DWORD pid = GetCurrentProcessId();
    for (int depth = 0; depth < 4; ++depth) {
        auto it = parent.find(pid);
        if (it == parent.end() || !it->second) return {};
        pid = it->second;
        std::wstring n = name.count(pid) ? name[pid] : L"";
        if (_wcsicmp(n.c_str(), L"cmd.exe") == 0 || _wcsicmp(n.c_str(), L"conhost.exe") == 0) continue;
        return ExePath(pid);
    }
    return {};
}

bool ReadAll(void* buf, DWORD n) {
    auto* p = (char*)buf;
    while (n) {
        DWORD got = 0;
        if (!ReadFile(g_in, p, n, &got, nullptr) || !got) return false;
        p += got;
        n -= got;
    }
    return true;
}

// To the extension (main thread only).
void WriteMessage(const char* data, uint32_t n) {
    DWORD wrote = 0;
    WriteFile(g_out, &n, 4, &wrote, nullptr);
    if (n) WriteFile(g_out, data, n, &wrote, nullptr);
}

bool SendTo(HWND sideck, ULONG_PTR kind, const std::string& data) {
    if (!sideck || !IsWindow(sideck)) return false;
    COPYDATASTRUCT cds{kind, (DWORD)data.size(), (void*)data.data()};
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(sideck, WM_COPYDATA, (WPARAM)g_wnd, (LPARAM)&cds, SMTO_ABORTIFHUNG, 3000, &result) != 0;
}

void FindSideck() {
    HWND s = FindWindowW(kSideckClass, nullptr);
    if (s == g_sideck.load()) return;
    if (s && !SendTo(s, kHello, g_browserExe)) return;  // try again on the next tick
    g_sideck = s;
    if (s) {
        static const char kSync[] = "{\"t\":\"sync\"}";
        WriteMessage(kSync, (uint32_t)(sizeof(kSync) - 1));
    }
}

LRESULT CALLBACK HostProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COPYDATA: {
            auto* cds = (COPYDATASTRUCT*)lp;
            if (!cds || cds->dwData != kMessage || cds->cbData > kMaxMessage) return FALSE;
            WriteMessage((const char*)cds->lpData, cds->cbData);
            return TRUE;
        }
        case WM_TIMER:
            if (wp == kTimerFind) FindSideck();
            return 0;
        case WM_HOST_EOF:
            SendTo(g_sideck, kBye, {});
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

int wmain(int, wchar_t**) {
    g_in = GetStdHandle(STD_INPUT_HANDLE);
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!g_in || g_in == INVALID_HANDLE_VALUE || !g_out || g_out == INVALID_HANDLE_VALUE) return 1;
    g_browserExe = Utf8(BrowserExe());

    WNDCLASSW wc{};
    wc.lpfnWndProc = HostProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"WindowPilesBrowserHost";
    RegisterClassW(&wc);
    g_wnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (!g_wnd) return 1;
    FindSideck();
    SetTimer(g_wnd, kTimerFind, 2000, nullptr);

    // The extension's messages, as they come; Chrome closing the pipe ends us.
    std::thread reader([] {
        for (;;) {
            uint32_t n = 0;
            if (!ReadAll(&n, 4) || n > kMaxMessage) break;
            std::string body(n, '\0');
            if (n && !ReadAll(body.data(), n)) break;
            SendTo(g_sideck, kMessage, body);
        }
        PostMessageW(g_wnd, WM_HOST_EOF, 0, 0);
    });

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    reader.detach();  // blocked in ReadFile only if Chrome still holds the pipe; the process is ending anyway
    return 0;
}
