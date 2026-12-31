#pragma once

#include <cstdint>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>

namespace nage64 {

enum class LogLevel : uint8_t {
    kDebug,
    kInfo,
    kWarn,
    kError,
};

class Logger {
public:
    Logger() = default;
    ~Logger();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    bool Init(const std::string& file_path, bool to_console, LogLevel min_level = LogLevel::kInfo);
    void Log(LogLevel level, std::string_view tag, std::string_view message);

    void Debug(std::string_view tag, std::string_view msg) { Log(LogLevel::kDebug, tag, msg); }
    void Info(std::string_view tag, std::string_view msg)  { Log(LogLevel::kInfo, tag, msg); }
    void Warn(std::string_view tag, std::string_view msg)  { Log(LogLevel::kWarn, tag, msg); }
    void Error(std::string_view tag, std::string_view msg) { Log(LogLevel::kError, tag, msg); }

private:
    std::mutex mutex_;
    std::ofstream file_;
    bool to_console_ = true;
    LogLevel min_level_ = LogLevel::kInfo;
};

} // namespace nage64
