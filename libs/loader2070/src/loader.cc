// Derived from lukts30/anno2070-mod-loader, src/loader.cpp (MIT).
#include "loader2070/loader.h"

#include "xml_operations.h"
#include "libs/xmlops8/src/xml_logging.h"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <set>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace loader2070 {
namespace fs = std::filesystem;
namespace {
std::mutex xmlMutex;

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return std::tolower(c); });
    return value;
}

nlohmann::json readModInfo(const fs::path& root) {
    const auto info = root / "modinfo.json";
    if (!fs::is_regular_file(info) || fs::is_symlink(info)) {
        throw std::runtime_error("modinfo.json is missing or is not a regular file");
    }
    const auto content = readFile(info);
    const auto metadata = nlohmann::json::parse(content.begin(), content.end(), nullptr, false);
    if (!metadata.is_object() || !metadata.contains("Anno") ||
        !metadata["Anno"].is_number_integer() || metadata["Anno"] != 5) {
        throw std::runtime_error("modinfo.json must be valid JSON with integer Anno: 5");
    }
    if (!metadata.contains("ModID") || !metadata["ModID"].is_string() ||
        metadata["ModID"].get<std::string>().find_first_not_of(" \t\r\n") == std::string::npos) {
        throw std::runtime_error("modinfo.json requires a non-empty ModID");
    }
    static const std::regex version_pattern{R"([0-9]+\.[0-9]+\.[0-9]+)"};
    if (!metadata.contains("Version") || !metadata["Version"].is_string() ||
        !std::regex_match(metadata["Version"].get<std::string>(), version_pattern)) {
        throw std::runtime_error("modinfo.json requires Version in MAJOR.Minor.patch format");
    }
    return metadata;
}

bool isModOps(pugi::xml_node node) { return lower(node.name()) == "modops"; }

fs::path contained(const fs::path& root, const fs::path& relative) {
    if (relative.empty() || relative.is_absolute()) throw std::runtime_error("Expected a mod-relative patch path");
    const auto actual = fs::weakly_canonical(root / relative);
    const auto child = actual.lexically_relative(root);
    if (child.empty() || *child.begin() == "..")
        throw std::runtime_error("include escapes package: " + relative.u8string());
    return actual;
}

// Retain the fork's include checks, including its 32-level nesting limit.
void checkIncludes(const Bytes& bytes, const fs::path& relative, const fs::path& root,
    std::set<fs::path>& active, const std::function<Bytes(const fs::path&)>& read, unsigned depth = 0) {
    const auto actual = contained(root, relative);
    if (depth > 32 || !active.insert(actual).second)
        throw std::runtime_error("include cycles or exceeds depth: " + relative.u8string());
    pugi::xml_document doc;
    if (!doc.load_buffer(bytes.data(), bytes.size()) || !isModOps(doc.document_element()))
        throw std::runtime_error("invalid patch XML: " + relative.u8string());
    const auto walk = [&](const auto& self, pugi::xml_node node) -> void {
        if (lower(node.name()) == "include") {
            std::string value = node.attribute("File").as_string();
            if (value.empty()) throw std::runtime_error("Include requires File");
            std::replace(value.begin(), value.end(), '\\', '/');
            const auto nested = value.front() == '/' ? fs::u8path(value.substr(1))
                : relative.parent_path() / fs::u8path(value);
            checkIncludes(read(nested), nested, root, active, read, depth + 1);
        }
        for (auto child : node.children()) self(self, child);
    };
    walk(walk, doc);
    active.erase(actual);
}

struct Writer : pugi::xml_writer {
    Bytes bytes;
    void write(const void* data, size_t size) override {
        const auto* begin = static_cast<const char*>(data);
        bytes.insert(bytes.end(), begin, begin + size);
    }
};

struct LogScope {
    std::string errors;
    explicit LogScope(const LogSink& log, bool verbose) {
        xmlops8::logging::SetSink([](std::string_view) {});
        xmlops8::logging::SetLevel(verbose ? xmlops8::logging::Level::Debug : xmlops8::logging::Level::Info);
        xmlops8::SetLogCallback([this, &log](xmlops8::LogLevel level, const xmlops8::LogContext& context, std::string_view message) {
            const auto text = context.mod_id.empty() ? std::string{message}
                : std::string{context.mod_id} + ": " + std::string{message};
            if (log) log(level, context, message);
            // Quality diagnostics are advisory; refused operations retain their own error type.
            if (context.type != xmlops8::LogType::Quality &&
                (level == xmlops8::LogLevel::Warning || level == xmlops8::LogLevel::Error)) {
                if (!errors.empty()) errors += '\n';
                errors += text;
            }
        });
    }
    ~LogScope() { xmlops8::logging::Reset(); }
};
} // namespace

std::string normalizeGamePath(const fs::path& path) {
    auto result = path.generic_u8string();
    std::replace(result.begin(), result.end(), '\\', '/');
    while (result.rfind("./", 0) == 0) result.erase(0, 2);
    return lower(std::move(result));
}

Bytes readFile(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("cannot read " + path.u8string());
    Bytes bytes(std::istreambuf_iterator<char>(input), {});
    if (input.bad()) throw std::runtime_error("cannot read " + path.u8string());
    return bytes;
}

std::string readModId(const fs::path& root) {
    if (!fs::exists(root / "modinfo.json")) return {};
    return readModInfo(root)["ModID"].get<std::string>();
}

Bytes applyXml(Bytes original, const fs::path& modRoot, const fs::path& relative,
    const Variables& variables, const std::optional<Bytes>& content, const LogSink& log, const Overrides& overrides, bool verbose, bool failOnDiagnostics, const std::optional<std::string>& modId) {
    std::lock_guard<std::mutex> guard(xmlMutex);
    const auto root = fs::canonical(modRoot);
    const auto read = [&](const fs::path& file) {
        const auto actual = contained(root, file);
        const auto found = overrides.find(normalizeGamePath(file.lexically_normal()));
        return found == overrides.end() ? readFile(actual) : found->second;
    };
    const auto patch = content ? *content : read(relative);
    auto doc = std::make_shared<pugi::xml_document>();
    const auto parsed = doc->load_buffer(original.data(), original.size(),
        pugi::parse_default | pugi::parse_declaration | pugi::parse_comments | pugi::parse_pi);
    if (!parsed) throw std::runtime_error(relative.u8string() + ": " + parsed.description());
    LogScope diagnostics(log, verbose);
    const auto id = modId ? *modId : readModId(root);
    std::set<fs::path> active;
    try {
        checkIncludes(patch, relative, root, active, read);
    } catch (const std::exception& error) {
        if (failOnDiagnostics) throw;
        if (log) log(xmlops8::LogLevel::Error, {xmlops8::LogType::General, id},
            std::string{error.what()} + " (" + relative.generic_u8string() + ":1)");
        return original;
    }
    auto activeVariables = variables;
    if (!id.empty()) activeVariables[id] = "true";
    const auto loader = [&](const fs::path& file) {
        auto bytes = read(file);
        return std::make_shared<xmlops8::XmlOperationContext>(bytes.data(), bytes.size(), file, id, &activeVariables);
    };
    auto context = std::make_shared<xmlops8::XmlOperationContext>(patch.data(), patch.size(), relative, id, &activeVariables, loader);
    auto operations = xmlops8::XmlOperation::GetXmlOperations(context, relative);
    xmlops8::XmlOperationIndex index;
    for (auto& operation : operations) operation.Apply(doc, xmlops8::XmlPatchType::Assets, verbose, &index);
    context->LogSlowOperationSummary();
    if (failOnDiagnostics && !diagnostics.errors.empty()) throw std::runtime_error(diagnostics.errors);
    if (operations.empty()) return original;
    unsigned flags = pugi::format_raw;
    if ((original.size() >= 3 && static_cast<unsigned char>(original[0]) == 0xef &&
            static_cast<unsigned char>(original[1]) == 0xbb && static_cast<unsigned char>(original[2]) == 0xbf) ||
        (original.size() >= 2 && ((static_cast<unsigned char>(original[0]) == 0xff && static_cast<unsigned char>(original[1]) == 0xfe) ||
                                 (static_cast<unsigned char>(original[0]) == 0xfe && static_cast<unsigned char>(original[1]) == 0xff))))
        flags |= pugi::format_write_bom;
    if (doc->first_child().type() != pugi::node_declaration) flags |= pugi::format_no_declaration;
    Writer writer;
    doc->save(writer, "", flags, parsed.encoding);
    if (writer.bytes.size() > UINT32_MAX) throw std::runtime_error("replacement exceeds native file size");
    return std::move(writer.bytes);
}

struct Session::Impl {
    struct Patch { fs::path root, relative; std::string id; Bytes bytes; bool modops; };
    std::map<std::string, std::vector<Patch>> plans;
    std::map<std::string, Bytes> cache;
    Variables variables;
    LogSink log;
    std::mutex mutex;

    explicit Impl(const fs::path& mods, LogSink sink) : log(std::move(sink)) {
        std::vector<fs::path> roots;
        for (const auto& item : fs::directory_iterator(mods)) {
            const auto name = item.path().filename().u8string();
            if (!item.is_directory() || name.empty() || name.front() == '-') continue;
            if (item.is_symlink()) throw std::runtime_error("symlink package is unsupported");
            roots.push_back(item.path());
        }
        std::sort(roots.begin(), roots.end());
        for (const auto& root : roots) {
            nlohmann::json metadata;
            try {
                metadata = readModInfo(root);
            } catch (const std::runtime_error& error) {
                if (log) log(xmlops8::LogLevel::Warning, {xmlops8::LogType::ModInfo},
                    "skip " + root.u8string() + ": " + error.what());
                continue;
            }
            const auto id = metadata["ModID"].get<std::string>();
            if (variables.contains(id)) {
                if (log) log(xmlops8::LogLevel::Warning, {xmlops8::LogType::ModInfo, id}, "duplicate ModID; skipping package");
                continue;
            }
            for (const auto* key : {"ModDependencies", "Dependencies", "LoadAfterIds"})
                if (metadata.contains(key) && !metadata[key].is_null() && !metadata[key].empty())
                    throw std::runtime_error(id + ": dependency ordering is not implemented for Anno 2070");
            variables[id] = "true";
            if (log) log(xmlops8::LogLevel::Info, {xmlops8::LogType::General, id}, "Loading mod");
            std::set<std::string> seen;
            for (const auto& folder : fs::directory_iterator(root)) {
                const auto folderName = lower(folder.path().filename().u8string());
                if (folderName != "data" && folderName != "addondata") continue;
                if (folder.is_symlink()) throw std::runtime_error("symlinks are not supported in mods");
                if (!folder.is_directory()) continue;
                for (const auto& item : fs::recursive_directory_iterator(folder.path())) {
                    if (item.is_symlink()) throw std::runtime_error("symlinks are not supported in mods");
                    if (!item.is_regular_file()) continue;
                    const auto name = lower(item.path().filename().u8string());
                    if (name.ends_with(".include.xml")) continue;
                    const auto relative = item.path().lexically_relative(root);
                    const auto path = normalizeGamePath(relative);
                    if (!seen.insert(path).second) throw std::runtime_error("duplicate normalized path " + path);
                    auto bytes = readFile(item.path());
                    pugi::xml_document doc;
                    const auto parsed = doc.load_buffer(bytes.data(), bytes.size());
                    const bool modops = isModOps(doc.document_element());
                    if (modops && !parsed) throw std::runtime_error("invalid patch XML: " + relative.u8string());
                    plans[path].push_back({root, relative, id, std::move(bytes), modops});
                }
            }
        }
    }
};

Session::Session(const fs::path& mods, LogSink log) : impl_(std::make_unique<Impl>(mods, std::move(log))) {}
Session::~Session() = default;
bool Session::contains(const fs::path& path) const { return impl_->plans.count(normalizeGamePath(path)) != 0; }
size_t Session::pathCount() const { return impl_->plans.size(); }
Bytes Session::compose(const fs::path& logicalPath, Bytes original) {
    return compose(logicalPath, [original = std::move(original)]() mutable { return std::move(original); });
}
Bytes Session::compose(const fs::path& logicalPath, const std::function<Bytes()>& readOriginal) {
    std::lock_guard<std::mutex> guard(impl_->mutex);
    const auto path = normalizeGamePath(logicalPath);
    const auto plan = impl_->plans.find(path);
    if (plan == impl_->plans.end()) return readOriginal();
    const auto cached = impl_->cache.find(path);
    if (cached != impl_->cache.end()) return cached->second;
    auto original = readOriginal();
    for (const auto& patch : plan->second) {
        if (impl_->log) impl_->log(xmlops8::LogLevel::Info, {xmlops8::LogType::General, patch.id},
            (patch.modops ? "Patching " : "Replacing ") + patch.relative.generic_u8string());
        original = patch.modops ? applyXml(std::move(original), patch.root, patch.relative, impl_->variables, patch.bytes, impl_->log)
                                : patch.bytes;
    }
    if (original.size() > UINT32_MAX) throw std::runtime_error("replacement exceeds native file size");
    if (impl_->log) impl_->log(xmlops8::LogLevel::Info, {},
        "Composed " + path + " (" + std::to_string(original.size()) + " bytes)");
    return impl_->cache.emplace(path, std::move(original)).first->second;
}
} // namespace loader2070
