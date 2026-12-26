#include "DllNotifier.hpp"
#include "Logger.hpp"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iostream>
#include <mutex>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#endif

namespace Marc {

namespace {

bool default_alerts_enabled() noexcept {
    const char* env = std::getenv("MARC_HEADLESS");
    if (env && (std::strcmp(env, "1") == 0 || std::strcmp(env, "true") == 0 || std::strcmp(env, "TRUE") == 0)) {
        return false;
    }
    return true;
}

std::atomic<bool> g_ui_alerts_enabled{ default_alerts_enabled() };
std::atomic<AlertCallback> g_alert_callback{ nullptr };
std::once_flag g_crash_handler_once;
std::atomic<bool> g_crash_alert_shown{ false };

thread_local const char* t_active_dll_func = nullptr;

#ifdef _WIN32
LPTOP_LEVEL_EXCEPTION_FILTER g_prev_unhandled_filter = nullptr;
PVOID g_veh_handle = nullptr;

std::wstring utf8_to_wide(const std::string& str) noexcept {
    if (str.empty()) return std::wstring();
    int size_needed = ::MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), nullptr, 0);
    if (size_needed <= 0) {
        size_needed = ::MultiByteToWideChar(CP_ACP, 0, str.data(), static_cast<int>(str.size()), nullptr, 0);
        if (size_needed <= 0) return L"MARC DLL Notification";
        std::wstring result(static_cast<size_t>(size_needed), L'\0');
        ::MultiByteToWideChar(CP_ACP, 0, str.data(), static_cast<int>(str.size()), &result[0], size_needed);
        return result;
    }
    std::wstring result(static_cast<size_t>(size_needed), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), &result[0], size_needed);
    return result;
}

const char* seh_code_description(DWORD code) noexcept {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:      return "Access Violation (Invalid Memory Read/Write)";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "Array Bounds Exceeded";
        case EXCEPTION_DATATYPE_MISALIGNMENT: return "Datatype Misalignment";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:    return "Floating-Point Divide by Zero";
        case EXCEPTION_FLT_INVALID_OPERATION: return "Floating-Point Invalid Operation";
        case EXCEPTION_FLT_OVERFLOW:          return "Floating-Point Overflow";
        case EXCEPTION_ILLEGAL_INSTRUCTION:   return "Illegal CPU Instruction";
        case EXCEPTION_IN_PAGE_ERROR:         return "In-Page Memory Error";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:    return "Integer Divide by Zero";
        case EXCEPTION_INT_OVERFLOW:          return "Integer Overflow";
        case EXCEPTION_PRIV_INSTRUCTION:      return "Privileged Instruction";
        case EXCEPTION_STACK_OVERFLOW:        return "Stack Overflow";
        default:                              return nullptr;
    }
}

bool is_fatal_hardware_exception(DWORD code) noexcept {
    return seh_code_description(code) != nullptr;
}

void report_hardware_crash(EXCEPTION_POINTERS* ep) noexcept {
    const char* active_fn = DllNotifier::active_dll_call();
    if (!active_fn || !ep || !ep->ExceptionRecord) {
        return;
    }

    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (!is_fatal_hardware_exception(code)) {
        return;
    }

    // Ensure only one fatal crash dialog is displayed even if handlers chain
    bool expected = false;
    if (!g_crash_alert_shown.compare_exchange_strong(expected, true)) {
        return;
    }

    // Avoid deep stack allocations in case of EXCEPTION_STACK_OVERFLOW
    if (code == EXCEPTION_STACK_OVERFLOW) {
        if (DllNotifier::ui_alerts_enabled()) {
            ::MessageBoxW(
                nullptr,
                L"A critical stack overflow occurred inside libmarcapi.dll.\n"
                L"Please check marc_log.txt for diagnostic details.",
                L"MARC Slicer DLL - Critical Fault",
                MB_OK | MB_ICONERROR | MB_SYSTEMMODAL | MB_SETFOREGROUND);
        }
        return;
    }

    const char* desc = seh_code_description(code);
    const void* addr = ep->ExceptionRecord->ExceptionAddress;

    char buf[768];
    std::snprintf(
        buf,
        sizeof(buf),
        "A critical unrecoverable fault occurred inside libmarcapi.dll before completion.\n\n"
        "DLL Function : %s\n"
        "Fault Type   : %s (0x%08lX)\n"
        "Fault Address: %p\n"
        "Log File     : %s\n\n"
        "The application cannot safely continue this operation.",
        active_fn,
        desc ? desc : "Hardware Exception",
        static_cast<unsigned long>(code),
        addr,
        Logger::instance().log_file_path().c_str());

    DllNotifier::show_fatal_crash("MARC Slicer DLL - Critical Fault", buf);
}

LONG WINAPI marc_vectored_handler(EXCEPTION_POINTERS* ep) noexcept {
    // Only inspect fatal hardware faults that happen while a thread is actively inside a MARC DLL entry point.
    // C++ exceptions (MSVC 0xE06D7363, GCC 0x20474343) are ignored here and caught by try/catch.
    if (DllNotifier::active_dll_call() != nullptr && ep && ep->ExceptionRecord) {
        if (is_fatal_hardware_exception(ep->ExceptionRecord->ExceptionCode)) {
            report_hardware_crash(ep);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

LONG WINAPI marc_unhandled_filter(EXCEPTION_POINTERS* ep) noexcept {
    if (DllNotifier::active_dll_call() != nullptr) {
        report_hardware_crash(ep);
    }
    if (g_prev_unhandled_filter) {
        return g_prev_unhandled_filter(ep);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif // _WIN32

void marc_abort_signal_handler(int /*sig*/) noexcept {
    const char* active_fn = DllNotifier::active_dll_call();
    if (!active_fn) {
        return;
    }

    bool expected = false;
    if (!g_crash_alert_shown.compare_exchange_strong(expected, true)) {
        return;
    }

    char buf[512];
    std::snprintf(
        buf,
        sizeof(buf),
        "An unexpected abort/termination signal occurred inside libmarcapi.dll.\n\n"
        "DLL Function: %s\n"
        "Log File    : %s",
        active_fn,
        Logger::instance().log_file_path().c_str());

    DllNotifier::show_fatal_crash("MARC Slicer DLL - Abnormal Termination", buf);
}

} // namespace

void DllNotifier::set_ui_alerts_enabled(bool enabled) noexcept {
    g_ui_alerts_enabled.store(enabled, std::memory_order_relaxed);
}

bool DllNotifier::ui_alerts_enabled() noexcept {
    return g_ui_alerts_enabled.load(std::memory_order_relaxed);
}

void DllNotifier::set_alert_callback(AlertCallback callback) noexcept {
    g_alert_callback.store(callback, std::memory_order_relaxed);
}

AlertCallback DllNotifier::alert_callback() noexcept {
    return g_alert_callback.load(std::memory_order_relaxed);
}

void DllNotifier::show_info(const std::string& title, const std::string& message) noexcept {
    dispatch(AlertSeverity::Info, title, message);
}

void DllNotifier::show_warning(const std::string& title, const std::string& message) noexcept {
    dispatch(AlertSeverity::Warning, title, message);
}

void DllNotifier::show_error(const std::string& title, const std::string& message) noexcept {
    dispatch(AlertSeverity::Error, title, message);
}

void DllNotifier::show_fatal_crash(const std::string& title, const std::string& message) noexcept {
    dispatch(AlertSeverity::FatalCrash, title, message);
}

void DllNotifier::dispatch(AlertSeverity severity, const std::string& title, const std::string& message) noexcept {
    try {
        const char* prefix = "[INFO] ";
        if (severity == AlertSeverity::Warning)    prefix = "[WARNING] ";
        if (severity == AlertSeverity::Error)      prefix = "[ERROR] ";
        if (severity == AlertSeverity::FatalCrash) prefix = "[FATAL] ";
        Logger::instance().log(std::string(prefix) + title + " - " + message);
    } catch (...) {
        // Never allow logging failures to interfere with alerting
    }

    AlertCallback cb = g_alert_callback.load(std::memory_order_relaxed);
    if (cb != nullptr) {
        try {
            cb(static_cast<int>(severity), title.c_str(), message.c_str());
        } catch (...) {
        }
        return;
    }

    if (!ui_alerts_enabled()) {
        return;
    }

#ifdef _WIN32
    UINT flags = MB_OK | MB_SETFOREGROUND;
    switch (severity) {
        case AlertSeverity::Info:
            flags |= MB_ICONINFORMATION;
            break;
        case AlertSeverity::Warning:
            flags |= MB_ICONWARNING;
            break;
        case AlertSeverity::Error:
            flags |= MB_ICONERROR | MB_TOPMOST;
            break;
        case AlertSeverity::FatalCrash:
            flags |= MB_ICONERROR | MB_SYSTEMMODAL | MB_TOPMOST;
            break;
    }
    const std::wstring wtitle = utf8_to_wide(title);
    const std::wstring wmsg   = utf8_to_wide(message);
    ::MessageBoxW(nullptr, wmsg.c_str(), wtitle.c_str(), flags);
#else
    std::cerr << "[" << title << "] " << message << std::endl;
#endif
}

void DllNotifier::install_crash_handlers() noexcept {
    std::call_once(g_crash_handler_once, []() noexcept {
#ifdef _WIN32
        // Last in VEH chain (First = 0) + top-level unhandled filter, active only when t_active_dll_func != nullptr
        g_veh_handle = ::AddVectoredExceptionHandler(0, &marc_vectored_handler);
        g_prev_unhandled_filter = ::SetUnhandledExceptionFilter(&marc_unhandled_filter);
#endif
        std::signal(SIGABRT, &marc_abort_signal_handler);
    });
}

void DllNotifier::enter_dll_call(const char* func_name, const char*& prev_out) noexcept {
    prev_out = t_active_dll_func;
    t_active_dll_func = func_name;
}

void DllNotifier::leave_dll_call(const char* prev_func) noexcept {
    t_active_dll_func = prev_func;
}

const char* DllNotifier::active_dll_call() noexcept {
    return t_active_dll_func;
}

} // namespace Marc
