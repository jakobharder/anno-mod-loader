#include "xml_logging.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <iterator>
#include <memory>
#include <ostream>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <share.h>
#endif

namespace xmlops8::logging {

namespace {

#ifdef _WIN32
constexpr std::string_view kEol = "\r\n";
#else
constexpr std::string_view kEol = "\n";
#endif

constexpr std::string_view kLevelNames[] = {"debug", "info", "warning", "error"};

Sink g_sink; // empty => stdout
Observer g_observer;
bool g_timestamps = true;
std::string g_line; // reused between calls

void AppendTimestamp(std::string& out)
{
    using namespace std::chrono;
    const auto now = floor<milliseconds>(system_clock::now());
    const std::time_t seconds = system_clock::to_time_t(now);
    const int millis = static_cast<int>((now - floor<std::chrono::seconds>(now)).count());

    std::tm local{};
#ifdef _WIN32
    ::localtime_s(&local, &seconds);
#else
    ::localtime_r(&seconds, &local);
#endif
    char buffer[32];
    const int size = std::snprintf(buffer, sizeof(buffer), "[%04d-%02d-%02d %02d:%02d:%02d.%03d] ", local.tm_year + 1900,
        local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec, millis);
    out.append(buffer, size > 0 ? static_cast<std::size_t>(size) : 0);
}

void AppendPrefix(std::string& line, Level level, const LogContext& context, bool timestamps)
{
    if (timestamps) AppendTimestamp(line);
    line += '[';
    line += kLevelNames[static_cast<std::size_t>(level)];
    line += "] ";
    if (!context.mod_id.empty()) {
        line += context.mod_id;
        line += ": ";
    }
}

std::FILE* OpenFile(const std::filesystem::path& file_path, bool truncate)
{
#ifdef _WIN32
    // _SH_DENYNO: others (the game, a text editor) may read the file while we hold it open.
    return ::_wfsopen(file_path.c_str(), truncate ? L"wb" : L"ab", _SH_DENYNO);
#else
    return std::fopen(file_path.c_str(), truncate ? "wb" : "ab");
#endif
}

} // namespace

namespace detail {

Level g_level = Level::Info;

void Write(Level level, const LogContext& mod, std::string_view format, std::format_args args)
{
    std::string& line = g_line;
    line.clear();
    AppendPrefix(line, level, mod, g_timestamps);
    const std::size_t message_begin = line.size();
    try {
        std::vformat_to(std::back_inserter(line), format, args);
    } catch (const std::format_error& error) {
        // A broken format string must not crash the host: drop the message.
        std::fprintf(stderr, "[*** LOG ERROR ***] %s (format: %.*s)\n", error.what(), static_cast<int>(format.size()), format.data());
        return;
    }
    line += kEol;

    if (g_sink) {
        g_sink(line);
    } else {
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fflush(stdout);
    }
    if (g_observer) {
        g_observer(level, mod, std::string_view(line).substr(message_begin, line.size() - kEol.size() - message_begin));
    }
}

} // namespace detail

std::string FormatLine(Level level, const LogContext& context, std::string_view message, bool timestamps)
{
    std::string line;
    AppendPrefix(line, level, context, timestamps);
    line += message;
    line += kEol;
    return line;
}

Sink MakeFileSink(const std::filesystem::path& file_path)
{
    std::error_code ec;
    if (file_path.has_parent_path()) {
        std::filesystem::create_directories(file_path.parent_path(), ec);
    }

    // Truncate by open+close in "wb", then append-open the file we actually write to. That interacts more
    // politely with external processes that truncate/rotate the file underneath us.
    if (std::FILE* truncated = OpenFile(file_path, true)) {
        std::fclose(truncated);
    } else {
        return {};
    }
    std::FILE* file = OpenFile(file_path, false);
    if (!file) {
        return {};
    }

    std::shared_ptr<std::FILE> handle(file, std::fclose); // std::function needs a copyable callable
    return [handle](std::string_view line) {
        std::fwrite(line.data(), 1, line.size(), handle.get());
        std::fflush(handle.get());
    };
}

Sink MakeStreamSink(std::ostream& stream)
{
    return [&stream](std::string_view line) { stream.write(line.data(), static_cast<std::streamsize>(line.size())); };
}

void SetSink(Sink sink)
{
    g_sink = std::move(sink);
}

void SetObserver(Observer observer)
{
    g_observer = std::move(observer);
}

void SetLevel(Level level)
{
    detail::g_level = level;
}

void SetTimestamps(bool enabled)
{
    g_timestamps = enabled;
}

void Reset()
{
    SetSink({});
    SetObserver({});
    SetLevel(Level::Info);
    SetTimestamps(true);
}

} // namespace xmlops8::logging
