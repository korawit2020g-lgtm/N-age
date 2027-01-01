#pragma once

#include "nage64/character_store.hpp"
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

    // Explicit write-safety gate (defaults to false / read-only).
    void set_allow_writes(bool allow) noexcept { allow_writes_.store(allow); }
    [[nodiscard]] bool allow_writes() const noexcept { return allow_writes_.load(); }

    // Parameterized character persistence (verified NAGE.dbo.CharInfo columns).
    bool LoadCharacter(uint32_t char_id, CharacterRecord& out_rec, std::string& out_error);
    bool SaveCharacterScalars(const CharacterRecord& rec, std::string& out_error);
    bool SaveCharacterBlobs(const CharacterRecord& rec, std::string& out_error);

    // Opt-in sidecar table dbo.Nage64CharExt storing versioned CharSnapshotV1 (CRC32 + 64-bit economy + +0..+10+ items).
    bool EnsureCharExtTable(std::string& out_error);
    bool SaveCharExtSnapshot(const CharSnapshotV1& snap, std::string& out_error);
    bool LoadCharExtSnapshot(uint32_t char_id, CharSnapshotV1& out_snap, std::string& out_error);

    // Async helpers running on the dedicated DB worker pool.
    void AsyncLoadCharacter(uint32_t char_id, std::function<void(bool ok, CharacterRecord rec, std::string err)> cb);
    void AsyncSaveCharacterScalars(CharacterRecord rec, std::function<void(bool ok, std::string err)> cb);

    // Enqueues an async task to run on the DB worker pool.
    void Enqueue(std::function<void()> task);

    // SQL query builders exposed for unit testing.
    static const char* SqlSelectItems() noexcept;
    static const char* SqlSelectNpcs() noexcept;
    static const char* SqlSelectNpcDrops() noexcept;
    static const char* SqlSelectUpgradeProbs() noexcept;
    static const char* SqlSelectMapPortals() noexcept;
    static const char* SqlSelectCharacterById() noexcept;
    static const char* SqlUpdateCharacterScalars() noexcept;
    static const char* SqlUpdateCharacterBlobs() noexcept;

private:
    void WorkerLoop();

    Logger& logger_;
    std::string conn_string_;
    std::atomic<bool> allow_writes_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_{false};
    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::queue<std::function<void()>> queue_;
    std::vector<std::thread> workers_;
};

} // namespace nage64
