#pragma once

// Internal logger of xml-operations. The public API is xml_operations_log.h.
// Line format: [2026-11-16 12:34:56.789] [info] message<EOL>

#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <iosfwd>
#include <string>
#include <string_view>

#include "xml_operations_log.h"

namespace xmlops8::logging {

enum class Level : std::uint8_t { Debug, Info, Warning, Error, Off /* threshold only */ };

using Sink = std::function<void(std::string_view line)>;

using Observer = std::function<void(Level level, const LogContext& context, std::string_view message)>;

// Formats an entry without touching the global sink or observer.
[[nodiscard]] std::string FormatLine(Level level, const LogContext& context,
    std::string_view message, bool timestamps = true);

/// Empty Sink on failure.
[[nodiscard]] Sink MakeFileSink(const std::filesystem::path& file_path);
[[nodiscard]] Sink MakeStreamSink(std::ostream& stream);

void SetSink(Sink sink);
void SetLevel(Level level);
void SetObserver(Observer observer);
void SetTimestamps(bool enabled);
void Reset();

namespace detail {
extern Level g_level;
void Write(Level level, const LogContext& mod, std::string_view format, std::format_args args);
} // namespace detail

[[nodiscard]] inline bool IsEnabled(Level level)
{
    return level >= detail::g_level && level != Level::Off;
}

template<typename... Args>
void Log(Level level, const LogContext& mod, std::format_string<Args...> format, Args&&... args)
{
    if (IsEnabled(level)) {
        detail::Write(level, mod, format.get(), std::make_format_args(args...));
    }
}

template<typename... Args>
void LogRuntime(Level level, const LogContext& mod, std::string_view format, const Args&... args)
{
    if (IsEnabled(level)) {
        detail::Write(level, mod, format, std::make_format_args(args...));
    }
}

template<typename... Args> void Debug(std::format_string<Args...> f, Args&&... a) { Log(Level::Debug, LogContext{}, f, std::forward<Args>(a)...); }
template<typename... Args> void Info(std::format_string<Args...> f, Args&&... a) { Log(Level::Info, LogContext{}, f, std::forward<Args>(a)...); }
template<typename... Args> void Warn(std::format_string<Args...> f, Args&&... a) { Log(Level::Warning, LogContext{}, f, std::forward<Args>(a)...); }
template<typename... Args> void Error(std::format_string<Args...> f, Args&&... a) { Log(Level::Error, LogContext{}, f, std::forward<Args>(a)...); }

template<typename... Args> void Debug(const LogContext& m, std::format_string<Args...> f, Args&&... a) { Log(Level::Debug, m, f, std::forward<Args>(a)...); }
template<typename... Args> void Info(const LogContext& m, std::format_string<Args...> f, Args&&... a) { Log(Level::Info, m, f, std::forward<Args>(a)...); }
template<typename... Args> void Warn(const LogContext& m, std::format_string<Args...> f, Args&&... a) { Log(Level::Warning, m, f, std::forward<Args>(a)...); }
template<typename... Args> void Error(const LogContext& m, std::format_string<Args...> f, Args&&... a) { Log(Level::Error, m, f, std::forward<Args>(a)...); }

} // namespace xmlops8::logging
