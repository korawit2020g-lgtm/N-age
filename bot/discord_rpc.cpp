#include "discord_rpc.h"
#include "game_api.h"
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>

namespace nage {

namespace {

constexpr char kDiscordClientId[] = "1345721904218112000";

std::mutex g_rpcMtx;
std::condition_variable g_rpcCv;
std::thread g_rpcThread;
HANDLE g_stopEvent = nullptr;
bool g_rpcInitialized = false;
bool g_rpcStopping = false;

bool g_curInWorld = false;
int g_curMapId = -1;
int g_curLevel = 0;
bool g_dirty = false;
int64_t g_startTimestamp = 0;

HANDLE g_pipe = INVALID_HANDLE_VALUE;
uint64_t g_nonceCounter = 1;

bool IsStopRequested() {
    if (g_stopEvent && WaitForSingleObject(g_stopEvent, 0) == WAIT_OBJECT_0) {
        return true;
    }
    std::lock_guard<std::mutex> lk(g_rpcMtx);
    return g_rpcStopping;
}

std::string WideToUtf8Rpc(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], n, nullptr, nullptr);
    return out;
}

std::string JsonEscapeRpc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

void ClosePipeHandle() {
    if (g_pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(g_pipe);
        g_pipe = INVALID_HANDLE_VALUE;
    }
}

bool WriteFrame(HANDLE pipe, uint32_t opcode, const std::string& json) {
    if (pipe == INVALID_HANDLE_VALUE) return false;
    uint32_t hdr[2] = { opcode, static_cast<uint32_t>(json.size()) };
    DWORD written = 0;
    if (!WriteFile(pipe, hdr, sizeof(hdr), &written, nullptr) || written != sizeof(hdr)) {
        return false;
    }
    if (!json.empty()) {
        size_t total = 0;
        while (total < json.size()) {
            DWORD chunk = 0;
            DWORD rem = static_cast<DWORD>(json.size() - total);
            if (!WriteFile(pipe, json.data() + total, rem, &chunk, nullptr) || chunk == 0) {
                return false;
            }
            total += chunk;
        }
    }
    return true;
}

bool ReadExactFromPipe(HANDLE pipe, void* dst, DWORD len) {
    DWORD total = 0;
    uint8_t* out = static_cast<uint8_t*>(dst);
    int idleSpins = 0;
    while (total < len) {
        if (IsStopRequested()) return false;
        DWORD avail = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr)) {
            return false;
        }
        if (avail == 0) {
            if (++idleSpins > 25) return false;
            if (g_stopEvent && WaitForSingleObject(g_stopEvent, 10) == WAIT_OBJECT_0) return false;
            continue;
        }
        idleSpins = 0;
        DWORD toRead = len - total;
        if (avail < toRead) toRead = avail;
        DWORD got = 0;
        if (!ReadFile(pipe, out + total, toRead, &got, nullptr) || got == 0) {
            return false;
        }
        total += got;
    }
    return true;
}

bool DrainIncomingFrames(HANDLE pipe) {
    if (pipe == INVALID_HANDLE_VALUE) return false;
    for (int i = 0; i < 4; ++i) {
        if (IsStopRequested()) return false;
        DWORD avail = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr)) {
            return false;
        }
        if (avail < 8) {
            break;
        }
        uint32_t hdr[2] = {};
        if (!ReadExactFromPipe(pipe, hdr, sizeof(hdr))) {
            return false;
        }
        uint32_t payloadLen = hdr[1];
        if (payloadLen > 65536) {
            return false;
        }
        if (payloadLen > 0) {
            std::string discard(payloadLen, '\0');
            if (!ReadExactFromPipe(pipe, &discard[0], payloadLen)) {
                return false;
            }
        }
    }
    return true;
}

bool EnsurePipeConnected() {
    if (g_pipe != INVALID_HANDLE_VALUE) return true;

    for (int i = 0; i <= 9; ++i) {
        if (IsStopRequested()) return false;
        wchar_t pipeName[64];
        std::swprintf(pipeName, 64, L"\\\\.\\pipe\\discord-ipc-%d", i);
        HANDLE h = CreateFileW(
            pipeName,
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            0,
            nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            std::string handshake = std::string("{\"v\":1,\"client_id\":\"") + kDiscordClientId + "\"}";
            if (WriteFrame(h, 0, handshake)) {
                if (g_stopEvent && WaitForSingleObject(g_stopEvent, 40) == WAIT_OBJECT_0) {
                    CloseHandle(h);
                    return false;
                }
                if (DrainIncomingFrames(h)) {
                    g_pipe = h;
                    return true;
                }
            }
            CloseHandle(h);
        }
    }
    return false;
}

std::string BuildActivityJson(const std::string& details, const std::string& state, DWORD pid, int64_t startTs, uint64_t nonce) {
    std::string json;
    json.reserve(256 + details.size() * 2 + state.size() * 2);
    json += "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":";
    json += std::to_string(static_cast<unsigned long>(pid));
    json += ",\"activity\":{\"details\":\"";
    json += JsonEscapeRpc(details);
    json += "\",\"state\":\"";
    json += JsonEscapeRpc(state);
    json += "\",\"timestamps\":{\"start\":";
    json += std::to_string(static_cast<long long>(startTs));
    json += "}}},\"nonce\":\"";
    json += std::to_string(static_cast<unsigned long long>(nonce));
    json += "\"}";
    return json;
}

void SendCurrentActivity(bool inWorld, int mapId, int level, int64_t startTs) {
    if (!EnsurePipeConnected()) return;

    std::string details;
    if (inWorld) {
        std::string mapUtf8 = WideToUtf8Rpc(GetMapDisplayName(mapId));
        if (mapUtf8.empty()) mapUtf8 = "World";
        details = mapUtf8 + " \xE2\x80\xA2 Lv." + std::to_string(level > 0 ? level : 1);
    } else {
        details = "\xE0\xB8\x81\xE0\xB8\xB3\xE0\xB8\xA5\xE0\xB8\xB1\xE0\xB8\x87\xE0\xB9\x80\xE0\xB8\xA5\xE0\xB8\xB7\xE0\xB8\xAD\xE0\xB8\x81\xE0\xB8\x95\xE0\xB8\xB1\xE0\xB8\xA7\xE0\xB8\xA5\xE0\xB8\xB0\xE0\xB8\x84\xE0\xB8\xA3"; // กำลังเลือกตัวละคร
    }
    const std::string state = "N-Station \xE2\x80\xA2 N-age 9.0";

    DWORD pid = GetCurrentProcessId();
    uint64_t nonce = g_nonceCounter++;
    std::string json = BuildActivityJson(details, state, pid, startTs, nonce);

    if (!WriteFrame(g_pipe, 1, json) || !DrainIncomingFrames(g_pipe)) {
        ClosePipeHandle();
        return;
    }
}

void RpcWorkerLoop() {
    auto lastSend = std::chrono::steady_clock::time_point{};
    for (;;) {
        bool inWorld = false;
        int mapId = -1;
        int level = 0;
        int64_t startTs = 0;
        bool shouldSend = false;

        {
            std::unique_lock<std::mutex> lk(g_rpcMtx);
            g_rpcCv.wait_for(lk, std::chrono::seconds(15), []() {
                return g_rpcStopping || g_dirty;
            });
            if (g_rpcStopping) break;

            auto now = std::chrono::steady_clock::now();
            bool elapsed15s = (lastSend == std::chrono::steady_clock::time_point{}) ||
                              (now - lastSend >= std::chrono::seconds(15));
            bool elapsedDebounce = (lastSend == std::chrono::steady_clock::time_point{}) ||
                                   (now - lastSend >= std::chrono::seconds(3));

            if (elapsed15s || (g_dirty && elapsedDebounce)) {
                inWorld = g_curInWorld;
                mapId = g_curMapId;
                level = g_curLevel;
                startTs = g_startTimestamp;
                g_dirty = false;
                shouldSend = true;
                lastSend = now;
            }
        }

        if (shouldSend) {
            SendCurrentActivity(inWorld, mapId, level, startTs);
        }
    }

    if (g_pipe != INVALID_HANDLE_VALUE) {
        WriteFrame(g_pipe, 2, "{}");
        ClosePipeHandle();
    }
}

struct RpcLifecycleGuard {
    ~RpcLifecycleGuard() {
        DiscordRpc::DetachOnProcessExit();
    }
};
RpcLifecycleGuard g_rpcLifecycleGuard;

} // namespace

void DiscordRpc::Init() {
    std::lock_guard<std::mutex> lk(g_rpcMtx);
    if (g_rpcInitialized) return;
    g_rpcStopping = false;
    if (!g_stopEvent) {
        g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    } else {
        ResetEvent(g_stopEvent);
    }
    g_curInWorld = false;
    g_curMapId = -1;
    g_curLevel = 0;
    g_dirty = true;
    g_startTimestamp = static_cast<int64_t>(std::time(nullptr));
    g_rpcInitialized = true;
    g_rpcThread = std::thread(RpcWorkerLoop);
}

void DiscordRpc::Update(bool inWorld, int mapId, int level) {
    std::lock_guard<std::mutex> lk(g_rpcMtx);
    if (!g_rpcInitialized || g_rpcStopping) return;
    if (g_curInWorld != inWorld || g_curMapId != mapId || g_curLevel != level) {
        g_curInWorld = inWorld;
        g_curMapId = mapId;
        g_curLevel = level;
        g_dirty = true;
        g_rpcCv.notify_one();
    }
}

void DiscordRpc::Shutdown() {
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lk(g_rpcMtx);
        if (!g_rpcInitialized && !g_rpcThread.joinable()) return;
        g_rpcStopping = true;
        g_rpcInitialized = false;
        if (g_stopEvent) SetEvent(g_stopEvent);
        toJoin = std::move(g_rpcThread);
    }
    g_rpcCv.notify_all();
    if (toJoin.joinable()) {
        toJoin.join();
    }
    std::lock_guard<std::mutex> lk(g_rpcMtx);
    if (g_stopEvent) {
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
    }
}

void DiscordRpc::DetachOnProcessExit() {
    std::thread toDetach;
    {
        std::lock_guard<std::mutex> lk(g_rpcMtx);
        g_rpcStopping = true;
        g_rpcInitialized = false;
        if (g_stopEvent) SetEvent(g_stopEvent);
        toDetach = std::move(g_rpcThread);
    }
    g_rpcCv.notify_all();
    if (toDetach.joinable()) {
        toDetach.detach();
    }
}

} // namespace nage
