#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace nage {
// Seconds until the announced server restart, as told by the server. INT_MIN = nothing announced.
void SetRestartNotice(int secondsLeft);
// Shows, moves, repaints or hides the banner. Call on the game window's thread.
void UpdateRestartNotice(HWND gameHwnd, bool inWorld);
void PaintRestartNotice(HDC hdc, const RECT& rc, int secondsLeft);
}
