#pragma once

#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace xmlops8 {

enum class LogLevel { Debug, Info, Warning, Error };

enum class LogType : std::uint8_t {
    General = 0,      // info and anything uncategorised
    FileOpen,         // file or include can't be opened, is missing or empty
    XmlParse,         // malformed xml, missing ModOps root
    ModOpSyntax,      // invalid ModOp structure: unknown op, duplicate or conflicting attributes
    XPathError,       // invalid xpath or failed path evaluation
    NodeNotFound,     // path or lookup matched nothing
    ExcessiveTargets, // ModOp path selected an unusually large mutation target set
    ModInfo,          // modinfo.json missing or invalid
    MissingDependency, // other_mod_id is the missing dependency
    Incompatible,     // other_mod_id is the conflicting mod
    Deprecated,       // mod_id is the deprecated id, other_mod_id its replacement
    OptionDefinition, // invalid option in modinfo.json
    OptionsFile,      // invalid user options file
    WrongAnno,        // modinfo Anno is not 8
    Quality,          // valid but problematic: avoidable loading time, collision-prone names
    Count,
};

/// Assigns an entry to a mod. The log line gets "<mod_id>: " in front, the callback gets the bare message.
/// The views are only valid during the call.
struct LogContext {
    LogType type = LogType::General;
    std::string_view mod_id;       // empty if not related to a mod
    std::string_view other_mod_id; // second mod involved (dependency, conflict, replacement), optional
};

// Logging is not thread safe.
using LogCallback = std::function<void(LogLevel level, const LogContext& context, std::string_view message)>;
void SetLogCallback(LogCallback callback);

bool InitLog(const std::filesystem::path& file_path);

void LogInfo(const LogContext& context, std::string_view message);
void LogWarn(const LogContext& context, std::string_view message);
void LogError(const LogContext& context, std::string_view message);

template<typename Arg, typename... Args>
void LogInfo(const LogContext& context, std::format_string<Arg, Args...> format, Arg&& arg, Args&&... args)
{
    LogInfo(context, std::string_view{ std::format(format, std::forward<Arg>(arg), std::forward<Args>(args)...) });
}
template<typename Arg, typename... Args>
void LogWarn(const LogContext& context, std::format_string<Arg, Args...> format, Arg&& arg, Args&&... args)
{
    LogWarn(context, std::string_view{ std::format(format, std::forward<Arg>(arg), std::forward<Args>(args)...) });
}
template<typename Arg, typename... Args>
void LogError(const LogContext& context, std::format_string<Arg, Args...> format, Arg&& arg, Args&&... args)
{
    LogError(context, std::string_view{ std::format(format, std::forward<Arg>(arg), std::forward<Args>(args)...) });
}

} // namespace xmlops8

// Keeps existing embedders (e.g. the Anno 8 game code) working with the unversioned namespace name.
namespace xmlops = xmlops8;
