#include "nage64/logger.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <iostream>

namespace nage64 {
namespace {

const char* LevelName(LogLevel lvl) noexcept {
    switch (lvl) {
        case LogLevel::kDebug: return "DEBUG";
        case LogLevel::kInfo:  return "INFO ";
        case LogLevel::kWarn:  return "WARN ";
        case LogLevel::kError: return "ERROR";
    }
    return "INFO ";
}

std::string CurrentTimestamp() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    const std::time_t t = system_clock::to_time_t(now);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%03d",
                  tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                  tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec,
                  static_cast<int>(ms.count()));
    return buf;
}

} // namespace

Logger::~Logger() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (file_.is_open()) {
        file_.flush();
        file_.close();
    }
}

bool Logger::Init(const std::string& file_path, bool to_console, LogLevel min_level) {
    std::lock_guard<std::mutex> lock(mutex_);
    to_console_ = to_console;
    min_level_ = min_level;

    if (!file_path.empty()) {
        std::error_code ec;
        const std::filesystem::path p(file_path);
        if (p.has_parent_path()) {
            std::filesystem::create_directories(p.parent_path(), ec);
        }
        file_.open(file_path, std::ios::out | std::ios::app);
        if (!file_.is_open()) {
            return false;
        }
    }
    return true;
}

void Logger::Log(LogLevel level, std::string_view tag, std::string_view message) {
    if (static_cast<uint8_t>(level) < static_cast<uint8_t>(min_level_)) {
        return;
    }

    const std::string line = CurrentTimestamp() + " [" + LevelName(level) + "] [" +
        std::string(tag) + "] " + std::string(message) + "\n";

    std::lock_guard<std::mutex> lock(mutex_);
    if (to_console_) {
        std::cout << line << std::flush;
    }
    if (file_.is_open()) {
        file_ << line << std::flush;
    }
}

} // namespace nage64
