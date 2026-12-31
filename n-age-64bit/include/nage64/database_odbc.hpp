#pragma once

#include "nage64/game_data.hpp"
#include "nage64/logger.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace nage64 {

// Native 64-bit SQL Server ODBC layer replacing 32-bit COM DBTHREAD.dll.
// Runs async DB jobs on a dedicated worker pool so network/tick loops never block.
class DatabaseOdbc {
public:
    explicit DatabaseOdbc(Logger& logger);
    ~DatabaseOdbc();

    DatabaseOdbc(const DatabaseOdbc&) = delete;
    DatabaseOdbc& operator=(const DatabaseOdbc&) = delete;

    // Configures ODBC connection string (kept out of git!) and starts worker threads.
    // Returns false only if worker initialization fails; an empty connection string leaves
    // the server running cleanly in offline/local mode.
    bool Start(std::string conn_string, uint32_t worker_threads = 2);
    void Stop();

    [[nodiscard]] bool is_configured() const noexcept { return !conn_string_.empty(); }
    [[nodiscard]] bool is_running() const noexcept { return running_.load(); }

    // Synchronous read-only catalog loader using verified NAGE.dbo.* column names.
    bool LoadCatalog(GameDataStore& store, std::string& out_error);

    // Enqueues an async task to run on the DB worker pool.
    void Enqueue(std::function<void()> task);

    // SQL query builders exposed for unit testing.
    static const char* SqlSelectItems() noexcept;
    static const char* SqlSelectNpcs() noexcept;
    static const char* SqlSelectNpcDrops() noexcept;
    static const char* SqlSelectUpgradeProbs() noexcept;
    static const char* SqlSelectMapPortals() noexcept;

private:
    void WorkerLoop();

    Logger& logger_;
    std::string conn_string_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_{false};
    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::queue<std::function<void()>> queue_;
    std::vector<std::thread> workers_;
};

} // namespace nage64
