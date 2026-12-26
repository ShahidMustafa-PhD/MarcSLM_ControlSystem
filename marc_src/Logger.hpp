// Logger.hpp
#pragma once

#include <fstream>
#include <mutex>
#include <string>

namespace Marc {

/**
 * @brief Thread-safe synchronous logger safe for Windows DLL lifecycle.
 *
 * Avoids spawning/joining background std::threads inside static singletons,
 * preventing Windows Loader Lock deadlocks during DLL_PROCESS_DETACH and
 * eliminating unbounded queue growth while ensuring every message is flushed
 * immediately to disk before any potential fault.
 */
class Logger {
public:
    static Logger& instance();

    void log(const std::string& message) noexcept;
    void start() noexcept {}
    void stop() noexcept {}

    std::string log_file_path() const noexcept;

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

private:
    Logger();
    ~Logger();

    mutable std::mutex file_mutex_;
    std::ofstream log_file_;
    std::string log_path_;
};

} // namespace Marc
