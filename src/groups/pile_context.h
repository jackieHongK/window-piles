// Reading a pile's context (groups/pile.h PileContext): its status as shown, words for it, and when.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

#include "groups/pile.h"

namespace wp {

// The status the card shows: the user's, else worked out — 진행 중 while it is being worked on, 회신 대기 when
// the next step is waiting on someone, 일시 중단 after a week untouched; else none (no chip).
PileStatus StatusOf(const Pile& pile);
const wchar_t* StatusLabel(PileStatus s);  // "진행 중", …; empty for None
// Chip colors (text, background) from the theme.
void StatusColors(PileStatus s, COLORREF& fg, COLORREF& bg);

uint64_t NowFileTime();  // UTC
// "방금", "12분 전", "3시간 전", "어제 오후 5:42", "12월 3일 오후 5:42".
std::wstring WhenText(uint64_t utc);
// Hours since then (0 when unknown).
double HoursSince(uint64_t utc);

}  // namespace wp
