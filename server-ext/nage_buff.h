#pragma once
#include <windows.h>
int NageGunPlus(WORD itemId);           // 0..10, 100 for the web gun, -1 if the item is not a gun
int NageGunSeconds(WORD itemId);        // 0 if the item is not a gun
bool NageIsHelpfulGunEffect(WORD espEffectNo);
extern "C" __declspec(dllexport) int NageBuffInstalled();
