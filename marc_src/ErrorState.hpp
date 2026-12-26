#ifndef ERRORSTATE_HPP
#define ERRORSTATE_HPP

#include <mutex>
#include <string>
#include "Logger.hpp"

namespace Marc {

class ErrorState {
public:
    static ErrorState& instance();

    void set_error(const std::string& message);
    void clear_error() noexcept;

    // Returns a thread-local snapshot pointer valid until the calling thread calls get_last_error() again
    const char* get_last_error() noexcept;
    bool has_error() noexcept;

    ErrorState(const ErrorState&) = delete;
    ErrorState& operator=(const ErrorState&) = delete;

private:
    ErrorState() = default;

    std::mutex error_mutex;
    std::string last_error;
};

} // namespace Marc

#endif // ERRORSTATE_HPP
