#include "nage64/peer_registry.hpp"

namespace nage64 {

void PeerRegistry::Register(PeerServerInfo info) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (info.session_id != 0) {
        if (const auto old = session_to_id_.find(info.session_id); old != session_to_id_.end()) {
            by_id_.erase(old->second);
        }
        session_to_id_[info.session_id] = info.server_id;
    }
    by_id_[info.server_id] = std::move(info);
}

bool PeerRegistry::RemoveByServerId(uint16_t server_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = by_id_.find(server_id);
    if (it == by_id_.end()) return false;
    if (it->second.session_id != 0) {
        session_to_id_.erase(it->second.session_id);
    }
    by_id_.erase(it);
    return true;
}

bool PeerRegistry::RemoveBySession(uint64_t session_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = session_to_id_.find(session_id);
    if (it == session_to_id_.end()) return false;
    const uint16_t sid = it->second;
    session_to_id_.erase(it);
    by_id_.erase(sid);
    return true;
}

bool PeerRegistry::FindById(uint16_t server_id, PeerServerInfo& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = by_id_.find(server_id);
    if (it == by_id_.end()) return false;
    out = it->second;
    return true;
}

bool PeerRegistry::FindFirstByType(uint8_t type, PeerServerInfo& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [_, info] : by_id_) {
        if (info.type == type) {
            out = info;
            return true;
        }
    }
    return false;
}

bool PeerRegistry::ForwardToType(uint8_t type, std::span<const uint8_t> payload) const {
    std::function<bool(std::span<const uint8_t>)> sender;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [_, info] : by_id_) {
            if (info.type == type && info.send_payload) {
                sender = info.send_payload;
                break;
            }
        }
    }
    return sender ? sender(payload) : false;
}

size_t PeerRegistry::count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return by_id_.size();
}

} // namespace nage64
