// Logger.cpp
#include "Logger.hpp"

#include <chrono>
#include <ctime>
#include <filesystem>

namespace Marc {

Logger& Logger::instance() {
    static Logger inst;
    return inst;
}

Logger::Logger() {
    try {
        std::filesystem::path p = std::filesystem::weakly_canonical("marc_log.txt");
        log_path_ = p.string();
    } catch (...) {
        log_path_ = "marc_log.txt";
    }
    log_file_.open(log_path_, std::ios::app);
}

Logger::~Logger() {
    std::lock_guard<std::mutex> lock(file_mutex_);
    if (log_file_.is_open()) {
        log_file_.flush();
        log_file_.close();
    }
}

void Logger::log(const std::string& message) noexcept {
    try {
        std::lock_guard<std::mutex> lock(file_mutex_);
        if (!log_file_.is_open()) {
            log_file_.open(log_path_, std::ios::app);
            if (!log_file_.is_open()) return;
        }

        const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm tm_buf{};
#ifdef _WIN32
        localtime_s(&tm_buf, &now);
#else
        localtime_r(&now, &tm_buf);
#endif
        char time_str[32]{};
        std::strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm_buf);

        log_file_ << "[" << time_str << "] " << message << "\n";
        log_file_.flush();
    } catch (...) {
        // Never throw from logger
    }
}

std::string Logger::log_file_path() const noexcept {
    return log_path_;
}

} // namespace Marc
