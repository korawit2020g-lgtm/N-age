#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <vector>

namespace nage {
struct BuffTime { RECT icon; int secondsLeft; };   // icon position in the game's own pixels
// Gun and wand buffs the game is drawing right now, in the order it draws them.
std::vector<BuffTime> ReadBuffTimes();
void FormatBuffTime(int secondsLeft, wchar_t (&out)[16]);
void PaintBuffTimes(HDC hdc, const std::vector<BuffTime>& buffs, int originX, int originY, double scaleX, double scaleY);
// Shows, moves, repaints or hides the numbers over the buff icons. Call on the game window's thread.
void UpdateBuffTimer(HWND gameHwnd, bool inWorld);
}
