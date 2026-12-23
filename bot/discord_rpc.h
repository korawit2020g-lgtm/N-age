#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace nage {

class DiscordRpc {
public:
    static void Init();
    static void Update(bool inWorld, int mapId, int level);
    static void Shutdown();
    static void DetachOnProcessExit();
};

} // namespace nage
