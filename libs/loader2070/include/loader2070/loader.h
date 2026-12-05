#pragma once

#include "xml_operations_log.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace loader2070 {
using Bytes = std::vector<char>;
using Variables = std::map<std::string, std::string>;
using Overrides = std::map<std::string, Bytes>;
using LogSink = xmlops8::LogCallback;

std::string normalizeGamePath(const std::filesystem::path& path);
Bytes readFile(const std::filesystem::path& path);
// Empty when modinfo.json is absent; invalid metadata throws.
std::string readModId(const std::filesystem::path& root);

// Shared by annomod and the native runtime. All 2070 XML uses xmlops8 unchanged.
// The CLI keeps mod diagnostics in the log; the runtime rejects failed patches.
Bytes applyXml(Bytes original, const std::filesystem::path& root,
    const std::filesystem::path& relative, const Variables& variables = {},
    const std::optional<Bytes>& patchContent = {}, const LogSink& log = {}, const Overrides& overrides = {},
    bool verbose = false, bool failOnDiagnostics = true, const std::optional<std::string>& modId = {});

class Session {
public:
    explicit Session(const std::filesystem::path& mods, LogSink log = {});
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    bool contains(const std::filesystem::path& path) const;
    size_t pathCount() const;
    // The first composition is retained until the session/game restarts.
    Bytes compose(const std::filesystem::path& path, Bytes original);
    Bytes compose(const std::filesystem::path& path, const std::function<Bytes()>& readOriginal);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace loader2070
