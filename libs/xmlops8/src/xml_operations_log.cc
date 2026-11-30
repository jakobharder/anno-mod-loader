#include "xml_operations_log.h"

#include <filesystem>
#include <utility>

#include "xml_logging.h"

namespace xmlops8 {

using logging::Level;

static_assert(static_cast<int>(LogLevel::Debug) == static_cast<int>(Level::Debug));
static_assert(static_cast<int>(LogLevel::Info) == static_cast<int>(Level::Info));
static_assert(static_cast<int>(LogLevel::Warning) == static_cast<int>(Level::Warning));
static_assert(static_cast<int>(LogLevel::Error) == static_cast<int>(Level::Error));

bool InitLog(const std::filesystem::path& file_path)
{
    auto sink = logging::MakeFileSink(file_path);
    const bool opened = static_cast<bool>(sink);
    if (opened) {
        logging::SetSink(std::move(sink));
    }
    logging::SetLevel(Level::Info);
    logging::SetTimestamps(true);
    return opened;
}

void LogInfo(const LogContext& context, std::string_view message) { logging::Info(context, "{}", message); }
void LogWarn(const LogContext& context, std::string_view message) { logging::Warn(context, "{}", message); }
void LogError(const LogContext& context, std::string_view message) { logging::Error(context, "{}", message); }

void SetLogCallback(LogCallback callback)
{
    if (!callback) {
        logging::SetObserver({});
        return;
    }
    logging::SetObserver([callback = std::move(callback)](Level level, const LogContext& context, std::string_view message) {
        callback(static_cast<LogLevel>(level), context, message);
    });
}

} // namespace xmlops8
