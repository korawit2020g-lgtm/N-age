#include "nage64/config.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>

namespace nage64 {
namespace {

std::string Trim(std::string s) {
    const auto is_ws = [](unsigned char c) { return std::isspace(c) != 0; };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), [&](char c) { return !is_ws(static_cast<unsigned char>(c)); }));
    s.erase(std::find_if(s.rbegin(), s.rend(), [&](char c) { return !is_ws(static_cast<unsigned char>(c)); }).base(), s.end());
    return s;
}

std::string ToLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool ParseBool(const std::string& v, bool fallback) {
    const auto low = ToLower(v);
    if (low == "1" || low == "true" || low == "yes" || low == "on") return true;
    if (low == "0" || low == "false" || low == "no" || low == "off") return false;
    return fallback;
}

bool ParseU32(const std::string& v, uint32_t& out) {
    try {
        size_t idx = 0;
        const unsigned long val = std::stoul(v, &idx, 10);
        if (idx != v.size()) return false;
        out = static_cast<uint32_t>(val);
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace

bool LoadConfigFile(const std::string& path, MapServerConfig& out_cfg, std::string& out_error) {
    std::ifstream in(path);
    if (!in.is_open()) {
        out_error = "Failed to open config file: " + path;
        return false;
    }

    std::string line;
    std::string section;
    size_t line_no = 0;

    while (std::getline(in, line)) {
        ++line_no;
        line = Trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') {
            continue;
        }
        if (line.front() == '[' && line.back() == ']') {
            section = ToLower(Trim(line.substr(1, line.size() - 2)));
            continue;
        }

        const auto eq = line.find('=');
        if (eq == std::string::npos) {
            out_error = "Malformed line " + std::to_string(line_no) + ": " + line;
            return false;
        }

        const std::string key = ToLower(Trim(line.substr(0, eq)));
        const std::string val = Trim(line.substr(eq + 1));
        uint32_t num = 0;

        if (key == "map_id" && ParseU32(val, num)) out_cfg.map_id = num;
        else if (key == "map_name") out_cfg.map_name = val;
        else if (key == "bind_address") out_cfg.bind_address = val;
        else if (key == "listen_port" && ParseU32(val, num) && num <= 65535) out_cfg.listen_port = static_cast<uint16_t>(num);
        else if (key == "max_clients" && ParseU32(val, num)) out_cfg.max_clients = num;
        else if (key == "tick_rate_hz" && ParseU32(val, num) && num > 0) out_cfg.tick_rate_hz = num;
        else if (key == "max_packets_per_sec" && ParseU32(val, num)) out_cfg.max_packets_per_sec = num;
        else if (key == "idle_timeout_sec" && ParseU32(val, num)) out_cfg.idle_timeout_sec = num;
        else if (key == "system_server_host") out_cfg.system_server_host = val;
        else if (key == "system_server_port" && ParseU32(val, num) && num <= 65535) out_cfg.system_server_port = static_cast<uint16_t>(num);
        else if (key == "agent_server_host") out_cfg.agent_server_host = val;
        else if (key == "agent_server_port" && ParseU32(val, num) && num <= 65535) out_cfg.agent_server_port = static_cast<uint16_t>(num);
        else if (key == "npc_server_host") out_cfg.npc_server_host = val;
        else if (key == "npc_server_port" && ParseU32(val, num) && num <= 65535) out_cfg.npc_server_port = static_cast<uint16_t>(num);
        else if (key == "odbc_conn_string") out_cfg.odbc_conn_string = val;
        else if (key == "odbc_allow_writes") out_cfg.odbc_allow_writes = ParseBool(val, out_cfg.odbc_allow_writes);
        else if (key == "max_upgrade_level" && ParseU32(val, num) && num <= 65535) out_cfg.max_upgrade_level = static_cast<uint16_t>(num);
        else if (key == "unlock_max_map_level") out_cfg.unlock_max_map_level = ParseBool(val, out_cfg.unlock_max_map_level);
        else if (key == "bulk_stack_enabled") out_cfg.bulk_stack_enabled = ParseBool(val, out_cfg.bulk_stack_enabled);
        else if (key == "legacy_drop_compat") out_cfg.legacy_drop_compat = ParseBool(val, out_cfg.legacy_drop_compat);
        else if (key == "drop_multiplier" && ParseU32(val, num) && num > 0) out_cfg.drop_multiplier = num;
        else if (key == "log_file") out_cfg.log_file = val;
        else if (key == "log_to_console") out_cfg.log_to_console = ParseBool(val, out_cfg.log_to_console);
    }

    return true;
}

} // namespace nage64
