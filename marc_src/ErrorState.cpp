// ErrorState.cpp
#include "ErrorState.hpp"

namespace Marc {

namespace {
thread_local std::string t_thread_last_error;
} // namespace

ErrorState& ErrorState::instance() {
    static ErrorState inst;
    return inst;
}

void ErrorState::set_error(const std::string& message) {
    try {
        t_thread_last_error = message;
    } catch (...) {
    }
    {
        std::lock_guard<std::mutex> lock(error_mutex);
        last_error = message;
    }
    Logger::instance().log("Error: " + message);
}

void ErrorState::clear_error() noexcept {
    try {
        t_thread_last_error.clear();
        std::lock_guard<std::mutex> lock(error_mutex);
        last_error.clear();
    } catch (...) {
    }
}

const char* ErrorState::get_last_error() noexcept {
    try {
        if (!t_thread_last_error.empty()) {
            return t_thread_last_error.c_str();
        }
        std::lock_guard<std::mutex> lock(error_mutex);
        t_thread_last_error = last_error;
    } catch (...) {
        return "Error retrieving last error state.";
    }
    return t_thread_last_error.c_str();
}

bool ErrorState::has_error() noexcept {
    try {
        if (!t_thread_last_error.empty()) {
            return true;
        }
        std::lock_guard<std::mutex> lock(error_mutex);
        return !last_error.empty();
    } catch (...) {
        return false;
    }
}

} // namespace Marc
