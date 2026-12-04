// The 끼어들기 key (Win+Alt+Space, sent as WM_HOTKEY; no keyboard or mouse input). Needs WindowPiles NOT
// running. Uses its own data folder (WINDOWPILES_DATA_DIR); there the key only touches "TW-" windows.
//
//   1. pile A (window 1) is open, window 2 is out too            → key: A folds, with window 2 in it
//   2. something came up: window 3 opens                          → key: window 3 becomes a new pile,
//                                                                   A opens again (windows 1 and 2)
//   3. back at A                                                  → key: A folds again, desk clear,
//                                                                   a "돌아가기" tab at the top
//   4. click that tab                                             → A opens again
//   5. window 4 opens while A is open, the key forgotten          → the tab offers "새 창 1개 따로 묶기";
//                                                                   a click makes it a pile, A stays open
//   6. the tab's "잠깐 딴 일" button                               → A folds, like the key
// Tab buttons are clicked with posted messages at the spots the app publishes (window properties).
#include "poc_common.h"

#include <string>
#include <vector>

using namespace poc;

namespace {

int g_fail = 0;
std::wstring g_bin;

void Check(bool ok, const char* what) {
    Print("[%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_fail;
}

std::wstring DataDir() { return g_bin + L"\\e2e-data"; }

HANDLE Launch(const std::wstring& exe, const std::wstring& args) {
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

std::string Member(HWND h) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    WINDOWPLACEMENT wp{sizeof(wp)};
    GetWindowPlacement(h, &wp);
    const RECT& r = wp.rcNormalPosition;
    char buf[512];
    snprintf(buf, sizeof(buf),
             "{\"hwnd\":\"%llu\",\"pid\":%lu,\"createTime\":\"%llu\",\"class\":\"TestWindowsClass\",\"exe\":\"\","
             "\"title\":\"%s\",\"hidden\":false,\"showCmd\":1,\"flags\":0,\"normal\":[%ld,%ld,%ld,%ld],\"maxPos\":[-1,-1]}",
             (unsigned long long)(uintptr_t)h, pid, (unsigned long long)ProcessCreateTime(pid),
             Utf8(WindowTitle(h)).c_str(), r.left, r.top, r.right, r.bottom);
    return buf;
}

std::vector<HWND> Cards() {
    std::vector<HWND> out;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        if (IsWindowVisible(h) && WindowClass(h) == L"WindowPilesPile") ((std::vector<HWND>*)lp)->push_back(h);
        return TRUE;
    }, (LPARAM)&out);
    return out;
}

void Key() { PostMessageW(FindWindowW(L"WindowPilesMain", nullptr), WM_HOTKEY, 1, 0); }

HWND Tab() {
    HWND found = nullptr;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        if (IsWindowVisible(h) && WindowClass(h) == L"WindowPilesFrameTab") *(HWND*)lp = h;
        return TRUE;
    }, (LPARAM)&found);
    return found;
}

// A posted click at the tab's button `prop` ("" = the middle of the tab).
bool ClickTab(const wchar_t* prop) {
    HWND tab = Tab();
    if (!tab) return false;
    LPARAM at;
    if (*prop) {
        at = (LPARAM)(INT_PTR)GetPropW(tab, prop);
        if (!at) return false;
    } else {
        RECT r;
        GetClientRect(tab, &r);
        at = MAKELPARAM(r.right / 2, r.bottom / 3);
    }
    PostMessageW(tab, WM_LBUTTONDOWN, MK_LBUTTON, at);
    PostMessageW(tab, WM_LBUTTONUP, 0, at);
    return true;
}

}  // namespace

// e2e_interrupt [path\to\WindowPiles.exe]   (default: the exe next to this test)
int wmain(int argc, wchar_t** argv) {
    InitProcess();
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    g_bin = self;
    g_bin = g_bin.substr(0, g_bin.find_last_of(L'\\'));
    std::wstring appExe = argc > 1 ? std::wstring(argv[1]) : g_bin + L"\\WindowPiles.exe";
    SetEnvironmentVariableW(L"WINDOWPILES_NO_RELAUNCH", L"1");
    SetEnvironmentVariableW(L"WINDOWPILES_DATA_DIR", DataDir().c_str());
    CreateDirectoryW(DataDir().c_str(), nullptr);
    CloseHandle(CreateFileW((DataDir() + L"\\firstrun.done").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    CloseHandle(CreateFileW((DataDir() + L"\\organizer.off").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    DeleteFileW((DataDir() + L"\\recovery.json").c_str());
    DeleteFileW((DataDir() + L"\\interrupt.off").c_str());
    if (FindWindowW(L"WindowPilesMain", nullptr)) {
        Print("WindowPiles is running; quit it first.\n");
        return 2;
    }

    HANDLE tw = Launch(g_bin + L"\\TestWindows.exe", L"--normal 4 --seconds 150");
    HWND w[4] = {};
    PumpUntil([&] {
        for (int i = 0; i < 4; ++i) w[i] = FindTopLevelByTitle(L"TW-Normal-" + std::to_wstring(i + 1));
        return w[0] && w[1] && w[2] && w[3];
    }, 5000);
    if (!w[0] || !w[1] || !w[2] || !w[3]) return 2;
    PumpUntil([&] { return IsWindowVisible(w[0]) && IsWindowVisible(w[1]) && IsWindowVisible(w[2]) && IsWindowVisible(w[3]); }, 3000);
    PumpFor(300);
    ShowWindow(w[2], SW_HIDE);  // opened later, when something comes up
    ShowWindow(w[3], SW_HIDE);  // ... and later still, with the key forgotten

    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    char head[128];
    snprintf(head, sizeof(head), "\"x\":%ld,\"y\":%ld", work.right - 340, work.top + 80);
    std::string a = std::string("{\"id\":1,\"name\":\"A\",\"customName\":true,\"color\":11107891,") + head +
                    ",\"folded\":true,\"members\":[" + Member(w[0]) + "],\"missing\":[]}";
    std::string state = "{\"schema\":1,\"piles\":[" + a + "]}";
    HANDLE f = CreateFileW((DataDir() + L"\\piles.json").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n;
    WriteFile(f, state.data(), (DWORD)state.size(), &n, nullptr);
    CloseHandle(f);

    HANDLE app = Launch(appExe, L"--autostart");
    PumpUntil([&] { return !IsWindowVisible(w[0]) && Cards().size() == 1; }, 6000);
    PumpFor(500);
    auto cards = Cards();
    if (cards.size() != 1) {
        Print("pile A's card didn't show\n");
        return 2;
    }
    // Open A: a click on its card (posted, not real mouse input).
    RECT cr;
    GetClientRect(cards[0], &cr);
    LPARAM at = MAKELPARAM(cr.right / 2, cr.bottom * 3 / 5);
    PostMessageW(cards[0], WM_LBUTTONDOWN, MK_LBUTTON, at);
    PostMessageW(cards[0], WM_LBUTTONUP, 0, at);
    bool open = PumpUntil([&] { return IsWindowVisible(w[0]); }, 3000);
    PumpFor(600);
    Check(open && IsWindowVisible(w[1]), "0) 더미 A를 펼침 (창 2도 화면에 나와 있음)");

    // 1) something came up: everything on the desk goes into A
    Key();
    bool cleared = PumpUntil([&] { return !IsWindowVisible(w[0]) && !IsWindowVisible(w[1]); }, 3000);
    PumpFor(400);
    Check(cleared, "1) 키: A가 창 2까지 품고 접힘 → 책상이 빔");
    Check(Cards().size() == 1, "1) 카드는 A 하나");

    // 2) the interruption: a new window; the key bundles it and goes back to A
    ShowWindow(w[2], SW_SHOWNA);
    PumpFor(400);
    Key();
    bool back = PumpUntil([&] { return IsWindowVisible(w[0]) && IsWindowVisible(w[1]) && !IsWindowVisible(w[2]); }, 3000);
    PumpFor(600);
    Check(back, "2) 키: 창 3은 접히고 A(창 1·2)가 다시 펼쳐짐");
    Check(Cards().size() == 1, "2) 창 3은 새 더미 카드로 (A는 펼쳐져 카드 없음)");

    // 3) the same key again: A folds, desk clear, two cards
    Key();
    bool again = PumpUntil([&] { return !IsWindowVisible(w[0]) && !IsWindowVisible(w[1]); }, 3000);
    PumpFor(600);
    Check(again && !IsWindowVisible(w[2]), "3) 키: A가 다시 접힘, 창 3은 그대로 접혀 있음");
    Check(Cards().size() == 2, "3) 카드 둘: A와 끼어든 일");
    Check(PumpUntil([] { return Tab() != nullptr; }, 2000), "3) 위쪽에 '돌아가기' 탭");

    // 4) the way back with the mouse
    ClickTab(L"");
    bool reopened = PumpUntil([&] { return IsWindowVisible(w[0]) && IsWindowVisible(w[1]); }, 3000);
    PumpFor(600);
    Check(reopened && !IsWindowVisible(w[2]) && Cards().size() == 1, "4) 탭 클릭: A가 다시 펼쳐짐 (창 3 더미는 카드로)");

    // 5) a window opened while A is open and left out: offered on the tab after a while (checked every 10 s)
    ShowWindow(w[3], SW_SHOWNA);
    bool offered = PumpUntil([] { HWND t = Tab(); return t && GetPropW(t, L"WindowPiles.strays") != nullptr; }, 25000);
    Check(offered, "5) 탭에 '새 창 1개 따로 묶기'");
    PumpFor(1500);  // long enough to be seen on screen
    ClickTab(L"WindowPiles.strays");
    bool bundled = PumpUntil([&] { return !IsWindowVisible(w[3]); }, 3000);
    PumpFor(600);
    Check(bundled && IsWindowVisible(w[0]) && IsWindowVisible(w[1]), "5) 클릭: 창 4는 새 더미로 접히고 A는 그대로 펼쳐져 있음");
    Check(Cards().size() == 2, "5) 카드 둘: 창 3 더미, 창 4 더미");
    HWND t = Tab();
    Check(t && !GetPropW(t, L"WindowPiles.strays"), "5) 묶은 뒤 제안이 사라짐");

    // 6) the tab's own interrupt button
    Check(ClickTab(L"WindowPiles.interrupt"), "6) 탭에 '잠깐 딴 일' 버튼");
    bool folded = PumpUntil([&] { return !IsWindowVisible(w[0]) && !IsWindowVisible(w[1]); }, 3000);
    PumpFor(600);
    Check(folded && Cards().size() == 3, "6) 버튼: A가 접혀 카드 셋");

    PostMessageW(FindWindowW(L"WindowPilesMain", nullptr), WM_ENDSESSION, TRUE, 0);
    WaitForSingleObject(app, 5000);
    CloseHandle(app);
    Check(IsWindowVisible(w[0]) && IsWindowVisible(w[1]) && IsWindowVisible(w[2]) && IsWindowVisible(w[3]),
          "끝: 앱을 끄면 창이 모두 돌아옴");
    TerminateProcess(tw, 0);
    CloseHandle(tw);
    Print("\n%s (%d failed)\n", g_fail ? "INTERRUPT FAILED" : "INTERRUPT PASSED", g_fail);
    return g_fail ? 1 : 0;
}
