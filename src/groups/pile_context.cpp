#include "pile_context.h"

#include "ui/theme.h"

namespace wp {

uint64_t NowFileTime() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

double HoursSince(uint64_t utc) {
    if (!utc) return 0;
    uint64_t now = NowFileTime();
    return now > utc ? (double)(now - utc) / 1e7 / 3600.0 : 0;
}

PileStatus StatusOf(const Pile& pile) {
    if (pile.ctx.status != PileStatus::None) return pile.ctx.status;
    if (pile.active) return PileStatus::Working;
    for (const wchar_t* w : {L"회신", L"답장", L"기다", L"대기", L"답변 오면"})
        if (pile.ctx.next.find(w) != std::wstring::npos) return PileStatus::Waiting;
    if (pile.ctx.at && HoursSince(pile.ctx.at) > 24 * 7) return PileStatus::Paused;
    return PileStatus::None;
}

const wchar_t* StatusLabel(PileStatus s) {
    switch (s) {
        case PileStatus::Working: return L"진행 중";
        case PileStatus::Waiting: return L"회신 대기";
        case PileStatus::Paused: return L"일시 중단";
        case PileStatus::Done: return L"완료";
        default: return L"";
    }
}

void StatusColors(PileStatus s, COLORREF& fg, COLORREF& bg) {
    using namespace theme;
    switch (s) {
        case PileStatus::Working: fg = kOk, bg = kOkSoft; break;
        case PileStatus::Waiting: fg = kWarn, bg = kWarnSoft; break;
        case PileStatus::Done: fg = kPrimary, bg = kPrimarySoft; break;
        default: fg = kSubtleFg, bg = kActive; break;
    }
}

std::wstring WhenText(uint64_t utc) {
    if (!utc) return {};
    double h = HoursSince(utc);
    if (h < 1.0 / 60) return L"방금";
    if (h < 1) return std::to_wstring((int)(h * 60)) + L"분 전";
    FILETIME ft{(DWORD)utc, (DWORD)(utc >> 32)}, local;
    SYSTEMTIME then{}, today{};
    FileTimeToLocalFileTime(&ft, &local);
    FileTimeToSystemTime(&local, &then);
    GetLocalTime(&today);
    auto dayNo = [](const SYSTEMTIME& t) {
        FILETIME f;
        SYSTEMTIME d{t.wYear, t.wMonth, 0, t.wDay};
        SystemTimeToFileTime(&d, &f);
        return (((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / (10000000ULL * 86400);
    };
    uint64_t days = dayNo(today) - dayNo(then);
    if (days == 0) return std::to_wstring((int)h) + L"시간 전";
    int hour = then.wHour % 12 == 0 ? 12 : then.wHour % 12;
    wchar_t clock[32];
    swprintf_s(clock, L"%s %d:%02d", then.wHour < 12 ? L"오전" : L"오후", hour, then.wMinute);
    if (days == 1) return std::wstring(L"어제 ") + clock;
    return std::to_wstring(then.wMonth) + L"월 " + std::to_wstring(then.wDay) + L"일 " + clock;
}

}  // namespace wp
