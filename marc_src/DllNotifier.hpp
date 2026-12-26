#pragma once

#include <string>

namespace Marc {

enum class AlertSeverity : int {
    Info       = 0,
    Warning    = 1,
    Error      = 2,
    FatalCrash = 3
};

using AlertCallback = void (*)(int severity, const char* title, const char* message);

/**
 * @brief Qt5-independent native alert and crash notification service for libmarcapi.dll.
 *
 * Uses Win32 MessageBoxW (user32.dll) on Windows so user alerts work independently of
 * any host GUI framework. Also installs a last-resort crash/fault handler active only
 * while execution is inside a DLL call.
 */
class DllNotifier {
public:
    static void set_ui_alerts_enabled(bool enabled) noexcept;
    static bool ui_alerts_enabled() noexcept;

    static void set_alert_callback(AlertCallback callback) noexcept;
    static AlertCallback alert_callback() noexcept;

    static void show_info(const std::string& title, const std::string& message) noexcept;
    static void show_warning(const std::string& title, const std::string& message) noexcept;
    static void show_error(const std::string& title, const std::string& message) noexcept;
    static void show_fatal_crash(const std::string& title, const std::string& message) noexcept;

    static void install_crash_handlers() noexcept;

    // Internal per-thread tracking of active DLL entry point
    static void enter_dll_call(const char* func_name, const char*& prev_out) noexcept;
    static void leave_dll_call(const char* prev_func) noexcept;
    static const char* active_dll_call() noexcept;

private:
    static void dispatch(AlertSeverity severity, const std::string& title, const std::string& message) noexcept;
};

/**
 * @brief RAII scope guard placed at every extern "C" DLL entry point.
 * Marks the calling thread as actively executing inside libmarcapi.dll so hardware
 * fault / crash handlers only trigger for faults originating inside DLL calls.
 */
class ScopedDllCallGuard {
public:
    explicit ScopedDllCallGuard(const char* func_name) noexcept
        : prev_func_(nullptr)
    {
        DllNotifier::install_crash_handlers();
        DllNotifier::enter_dll_call(func_name, prev_func_);
    }

    ~ScopedDllCallGuard() noexcept {
        DllNotifier::leave_dll_call(prev_func_);
    }

    ScopedDllCallGuard(const ScopedDllCallGuard&) = delete;
    ScopedDllCallGuard& operator=(const ScopedDllCallGuard&) = delete;
    ScopedDllCallGuard(ScopedDllCallGuard&&) = delete;
    ScopedDllCallGuard& operator=(ScopedDllCallGuard&&) = delete;

private:
    const char* prev_func_;
};

} // namespace Marc
