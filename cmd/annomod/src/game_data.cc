#include "game_data.h"
#include "rda.h"
#include "extraction_manifest.h"

#include "pugixml.hpp"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace {
using namespace gamedata;
using json = nlohmann::json;
constexpr int formatVersion = 2;
std::string trim(std::string text) {
    auto first = text.find_first_not_of(" \t\r\n");
    return first == std::string::npos ? "" : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}
// xmldoc.val consists of direct text and CDATA only, without descendant text.
std::string value(pugi::xml_node node) {
    std::string text;
    for (auto child : node.children()) if (child.type() == pugi::node_pcdata || child.type() == pugi::node_cdata) text += child.value();
    return text;
}
void visit(pugi::xml_node node, const std::function<void(pugi::xml_node)>& callback) {
    if (node.type() == pugi::node_element) callback(node);
    for (auto child : node.children()) if (child.type() == pugi::node_element) visit(child, callback);
}
void parse(pugi::xml_document& doc, std::vector<char>& data, const std::string& filename) {
    auto result = doc.load_buffer_inplace(data.data(), data.size(), (pugi::parse_default & ~pugi::parse_eol) | pugi::parse_ws_pcdata);
    if (!result) throw std::runtime_error("Invalid XML " + filename + ": " + result.description());
    size_t roots = 0; for (auto node : doc.children()) if (node.type() == pugi::node_element) ++roots;
    if (roots != 1) throw std::runtime_error("Expected one XML root in " + filename);
}
json field(pugi::xml_node node) {
    json result = {{"name", value(node.child("Name"))}, {"dataType", node.child("DataType") ? value(node.child("DataType")) : "Unknown"}, {"children", json::array()}};
    for (auto child : node.child("Items").children("ValueDefinition")) result["children"].push_back(field(child));
    for (const auto* name : {"VariableType", "DataSet", "InnerDataSet", "Description", "NeededProperty"}) {
        std::string key = name; key[0] = char(std::tolower(key[0]));
        if (node.child(name)) result[key] = value(node.child(name));
    }
    for (const auto* name : {"AllowedTemplates", "AllowedProperties"}) if (node.child(name)) {
        json list = json::array(); std::istringstream input(value(node.child(name))); std::string item;
        while (std::getline(input, item, ';')) if (!trim(item).empty()) list.push_back(trim(item));
        std::string key = name; key[0] = char(std::tolower(key[0])); result[key] = std::move(list);
    }
    for (const auto* name : {"Min", "Max"}) if (node.child(name)) {
        auto text = trim(value(node.child(name)));
        if (!text.empty()) {
            char* end; double number = std::strtod(text.c_str(), &end);
            if (end == text.c_str() + text.size() && std::isfinite(number)) {
                std::string key = name; key[0] = char(std::tolower(key[0])); result[key] = number == 0 ? 0.0 : number;
            }
        }
    }
    if (node.child("AllowEmpty")) result["allowEmpty"] = value(node.child("AllowEmpty")) == "1";
    return result;
}
bool hasChildren(pugi::xml_node node) {
    for (auto child : node.children()) if (child.type() == pugi::node_element) return true;
    return false;
}
json* findField(json& fields, const std::string& name) {
    for (auto& field : fields) if (field["name"] == name) return &field;
    return nullptr;
}
json inferred(const char* name) { return {{"name", name}, {"dataType", "Unknown"}, {"children", json::array()}, {"childrenComplete", false}}; }
void inferChildren(json& fields, pugi::xml_node node) {
    for (auto child : node.children()) {
        if (child.type() != pugi::node_element || std::string(child.name()) == "ContainerValues") continue;
        auto definition = findField(fields, child.name());
        if (!definition) { fields.push_back(inferred(child.name())); definition = &fields.back(); }
        if (hasChildren(child)) inferChildren((*definition)["children"], child);
        else (*definition)["defaultValue"] = value(child);
    }
}
void applyDefaults(json& fields, pugi::xml_node node, bool container) {
    for (auto child : node.children()) if (child.type() == pugi::node_element
        && std::string(child.name()) != "ContainerValues" && !findField(fields, child.name())) {
        auto definition = inferred(child.name()); inferChildren(definition["children"], child); fields.push_back(std::move(definition));
    }
    for (auto& definition : fields) {
        auto child = node.child(definition["name"].get<std::string>().c_str()); if (!child) continue;
        auto& children = definition["children"];
        if (children.empty() && !hasChildren(child)) definition["defaultValue"] = value(child);
        auto type = definition["dataType"].get<std::string>();
        if ((type == "Variable" || type == "FloatOrPercental" || type == "Upgrade" || type == "Color" || type == "Time")
            && (children.empty() || !definition.value("childrenComplete", true)) && hasChildren(child)) {
            definition["childrenComplete"] = false; inferChildren(children, child);
        }
        if (type == "Struct") applyDefaults(children, child, container);
        else if (container && (type == "Vector" || type == "Array")) applyDefaults(children, child, false);
    }
}
json metadata(Source& source, const std::string& base, bool anno117) {
    // Keep the JS Map insertion order in the serialized [key,value] representation.
    json templates = json::array(), properties = json::array(), datasets = json::array();
    auto put = [](json& entries, const std::string& name, json data) {
        for (auto& entry : entries) if (entry[0] == name) { entry[1] = std::move(data); return; }
        entries.push_back(json::array({name, std::move(data)}));
    };
    auto propertyPath = base + (anno117 ? "/properties-meta.xml" : "/properties-toolone.xml");
    auto propertyData = source.read(propertyPath); pugi::xml_document propertyDoc; parse(propertyDoc, propertyData, propertyPath);
    visit(propertyDoc, [&](auto node) {
        if (std::string(node.name()) != "Property") return;
        auto name = value(node.child("Name")); if (name.empty()) return;
        json fields = json::array(); for (auto child : node.children("ValueDefinition")) fields.push_back(field(child));
        put(properties, name, {{"name", name}, {"fields", std::move(fields)}});
    });
    {
        auto data = source.read(base + "/templates.xml"); pugi::xml_document doc; parse(doc, data, "templates.xml");
        visit(doc, [&](auto node) {
            if (std::string(node.name()) != "Template") return;
            auto name = value(node.child("Name")); if (name.empty()) return;
            json list = json::array(); for (auto child : node.child("Properties").children()) if (child.type() == pugi::node_element) list.push_back(child.name());
            put(templates, name, {{"name", name}, {"properties", std::move(list)}});
        });
    }
    {
        auto data = source.read(anno117 ? "data/base/config/game/datasets.xml" : base + "/datasets.xml");
        pugi::xml_document doc; parse(doc, data, "datasets.xml");
        visit(doc, [&](auto node) {
            if (std::string(node.name()) != "DataSet") return;
            auto name = value(node.child("Name")); if (name.empty()) return;
            json list = json::array(); for (auto item : node.child("Items").children("Item")) { auto text = value(item.child("Name")); if (!text.empty()) list.push_back(text); }
            put(datasets, name, std::move(list));
        });
    }
    std::map<std::string, size_t> positions;
    for (size_t i = 0; i < properties.size(); ++i) positions[properties[i][0].get<std::string>()] = i;
    auto defaults = [&](auto& doc) { visit(doc, [&](auto node) {
        std::string name = node.name(); if (name != "DefaultValues" && name != "DefaultContainerValues") return;
        for (auto property : node.children()) {
            auto found = positions.find(property.name());
            if (property.type() == pugi::node_element && found != positions.end()) applyDefaults(properties[found->second][1]["fields"], property, name == "DefaultContainerValues");
        }
    }); };
    defaults(propertyDoc);
    {
        auto data = source.read(base + "/properties.xml"); pugi::xml_document doc; parse(doc, data, "properties.xml"); defaults(doc);
    }
    return {{"templates", std::move(templates)}, {"properties", std::move(properties)}, {"datasets", std::move(datasets)}};
}
json assetSymbols(Source& source, const std::string& base) {
    auto data = source.read(base + "/assets.xml"); pugi::xml_document doc; parse(doc, data, "assets.xml");
    json assets = json::array();
    std::map<std::string, json> propertyLists;
    // Post-order matches the streaming JS scanner, including nested Asset elements.
    std::function<void(pugi::xml_node)> scan = [&](auto node) {
        for (auto child : node.children()) if (child.type() == pugi::node_element) scan(child);
        if (std::string(node.name()) != "Asset") return;
        auto standard = node.child("Values").child("Standard"); auto guid = trim(value(standard.child("GUID"))); if (guid.empty()) return;
        json asset = {{"guid", guid}, {"properties", json::array()}}; std::set<std::string> seen;
        for (auto child : node.child("Values").children()) if (child.type() == pugi::node_element && seen.insert(child.name()).second) asset["properties"].push_back(child.name());
        std::string propertyKey;
        for (const auto& name : seen) { if (!propertyKey.empty()) propertyKey += ';'; propertyKey += name; }
        auto previous = propertyLists.find(propertyKey);
        if (previous != propertyLists.end()) asset["properties"] = previous->second;
        else propertyLists[propertyKey] = asset["properties"];
        for (const auto& item : std::vector<std::pair<const char*, std::string>>{{"template", trim(value(node.child("Template")))}, {"baseAsset", trim(value(node.child("BaseAssetGUID")))}, {"name", trim(value(standard.child("Name")))}})
            if (!item.second.empty()) asset[item.first] = item.second;
        assets.push_back(std::move(asset));
    };
    scan(doc); return assets;
}
std::regex glob(std::string text) {
    std::replace(text.begin(), text.end(), '\\', '/'); std::string result = "^";
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '*') {
            if (i + 1 < text.size() && text[i + 1] == '*') {
                ++i;
                if (i + 1 < text.size() && text[i + 1] == '/') { ++i; result += "(?:.*/)?"; } else result += ".*";
            } else result += "[^/]*";
        } else if (c == '?') result += "[^/]";
        else { if (std::string(".^$|()[]{}+\\").find(c) != std::string::npos) result += '\\'; result += c; }
    }
    return std::regex(result + "$", std::regex::ECMAScript | std::regex::icase);
}
struct OutputStatus { fs::file_status file, parent; };
OutputStatus safeOutput(const fs::path& path) {
    // Refuse symlink destinations and parents, including symlinks out of an extraction root.
    OutputStatus result;
    unsigned depth = 0;
    for (auto parent = fs::absolute(path); !parent.empty() && parent != parent.root_path(); parent = parent.parent_path(), ++depth) {
        const auto status = fs::symlink_status(parent);
        if (fs::is_symlink(status)) throw std::runtime_error("Refusing symlink output: " + parent.u8string());
        if (depth == 0) result.file = status;
        else if (depth == 1) result.parent = status;
    }
    return result;
}
// The caller supplies the status from a fresh safety check immediately before writing.
void writeValidated(const fs::path& path, const char* data, size_t size, const OutputStatus& status) {
    if (!path.parent_path().empty() && !fs::is_directory(status.parent)) fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output || !output.write(data, static_cast<std::streamsize>(size))) throw std::runtime_error("Cannot write " + path.u8string());
    output.close();
    if (!output) throw std::runtime_error("Cannot finish writing " + path.u8string());
}
void write(const fs::path& path, const char* data, size_t size) {
    writeValidated(path, data, size, safeOutput(path));
}
void writeJson(const fs::path& path, const json& data) { auto text = data.dump(); write(path, text.data(), text.size()); }
void saveManifest(const fs::path& path, const ExtractionManifest& manifest, bool complete) {
    const auto packed = manifest.encode(complete);
    const auto temporary = path.parent_path() / (std::string(extractionManifestName) + ".tmp");
    safeOutput(path);
    write(temporary, packed.data(), packed.size());
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
        throw std::runtime_error("Cannot replace extraction manifest: " + path.u8string());
#else
    fs::rename(temporary, path);
#endif
}
}

int gameDataCommand(const std::string& command, const std::string& game, int argc, const char** argv) {
    try {
        fs::path sourcePath, output, cache; std::string relative;
        std::vector<std::regex> filters; bool asJson = false, literal = false, force = false;
        std::vector<std::string> positional;
        std::set<std::string> supplied;
        for (int i = 0; i < argc; ++i) {
            std::string arg = argv[i];
            auto next = [&]() { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + arg); return std::string(argv[++i]); };
            if (literal) positional.push_back(arg);
            else if (arg == "--") literal = true;
            else if (arg == "--filter") filters.push_back(glob(next()));
            else if (arg == "--json") asJson = true;
            else if (arg == "--force") force = true;
            else if (arg == "--rda" || arg == "--source" || arg == "-o" || arg == "--cache") {
                const auto option = arg == "--source" ? "--rda" : arg;
                if (!supplied.insert(option).second) throw std::runtime_error("Duplicate " + option);
                auto text = next();
                if (arg == "--rda" || arg == "--source") sourcePath = fs::u8path(text);
                else if (arg == "-o") output = fs::u8path(text);
                else if (arg == "--cache") cache = fs::u8path(text);
            } else if (!arg.empty() && arg[0] != '-') positional.push_back(arg);
            else throw std::runtime_error("Unexpected argument: " + arg);
        }
        size_t first = 0;
        if (!supplied.count("--rda")) {
            if (positional.empty()) throw std::runtime_error("Specify source: archive.rda, game folder or extracted folder");
            sourcePath = fs::u8path(positional[first++]);
        }
        if (sourcePath.empty()) throw std::runtime_error("Source path must not be empty");
        if (positional.size() - first != (command == "read" ? 1u : 0u))
            throw std::runtime_error(command == "read" ? "Specify source and one game-relative filename" : "Specify exactly one source");
        if (command == "read") relative = safePath(positional[first]);
        if ((command == "extract" || command == "index") && output.empty()) throw std::runtime_error("Specify -o <directory> (index also accepts -o -)");
        if (command != "list" && asJson) throw std::runtime_error("--json is only valid for list");
        if (command != "extract" && force) throw std::runtime_error("--force is only valid for extract");
        if (command != "list" && command != "extract" && !filters.empty()) throw std::runtime_error("--filter is only valid for list/extract");
        if (command != "index" && !cache.empty()) throw std::runtime_error("--cache is only valid for index");
        if ((command == "read" || command == "list") && !output.empty()) throw std::runtime_error("read/list write to stdout");
        if (!output.empty() && output != "-") output = fs::weakly_canonical(output);
        if (!cache.empty()) cache = fs::weakly_canonical(cache);
        Source source(sourcePath);
        if (command == "read") {
#ifdef _WIN32
            _setmode(_fileno(stdout), _O_BINARY);
#endif
            auto data = source.read(relative); std::cout.write(data.data(), data.size());
        } else if (command == "index") {
            bool anno117 = game == "117";
            std::string base = anno117 ? "data/base/config/export" : "data/config/export/main/asset";
            std::string textPath = anno117 ? "data/base/config/gui/texts_english.xml" : "data/config/gui/texts_english.xml";
            std::string signature; fs::path cacheFile; json database;
            if (!cache.empty()) {
                std::vector<std::string> required = {base + "/assets.xml", base + "/templates.xml", base + "/properties.xml",
                    base + (anno117 ? "/properties-meta.xml" : "/properties-toolone.xml"),
                    anno117 ? "data/base/config/game/datasets.xml" : base + "/datasets.xml"};
                required.push_back(textPath);
                signature = "selection-v2:" + source.signature(required);
                std::string identity = fs::absolute(sourcePath).u8string() + ":" + game + ":english";
                uint64_t hash = 14695981039346656037ull; for (unsigned char c : identity) { hash ^= c; hash *= 1099511628211ull; }
                std::ostringstream name; name << std::hex << hash; cacheFile = cache / (name.str() + ".json");
                try {
                    std::ifstream input(cacheFile); json cached; input >> cached;
                    if (cached.value("signature", "") == signature && cached["database"].value("formatVersion", 0) == formatVersion
                        && cached["database"]["assets"].is_array() && cached["database"]["metadata"].is_object()) database = std::move(cached["database"]);
                } catch (...) { /* Invalid/missing snapshots are rebuilt. */ }
            }
            if (database.is_null()) {
                database = {{"formatVersion", formatVersion}, {"game", game}, {"language", "english"}, {"templatesResolved", true}};
                database["assets"] = assetSymbols(source, base);
                database["metadata"] = metadata(source, base, anno117);
                // Resolve the vanilla baseline once. Keep BaseAssetGUID for property capabilities,
                // but consumers do not need to follow it to obtain an asset's template.
                auto& assets = database["assets"];
                std::map<std::string, size_t> byGuid;
                for (size_t i = 0; i < assets.size(); ++i) byGuid[assets[i]["guid"].get<std::string>()] = i;
                std::map<std::string, std::string> resolved;
                std::set<std::string> finished;
                for (const auto& item : byGuid) {
                    auto id = item.first;
                    std::vector<std::string> chain;
                    std::set<std::string> seen;
                    std::string name;
                    while (seen.insert(id).second) {
                        if (finished.count(id)) {
                            auto known = resolved.find(id);
                            if (known != resolved.end()) name = known->second;
                            break;
                        }
                        auto found = byGuid.find(id); if (found == byGuid.end()) break;
                        chain.push_back(id);
                        const auto& asset = assets[found->second];
                        if (asset.contains("template")) { name = asset["template"].get<std::string>(); break; }
                        if (!asset.contains("baseAsset")) break;
                        id = asset["baseAsset"].get<std::string>();
                    }
                    for (const auto& guid : chain) {
                        finished.insert(guid);
                        if (!name.empty()) resolved[guid] = name;
                    }
                }
                for (auto& asset : assets) {
                    auto found = resolved.find(asset["guid"].get<std::string>());
                    if (found != resolved.end()) asset["template"] = found->second;
                }
                database["texts"] = json::object();
                auto textData = source.read(textPath, true);
                if (!textData.empty()) {
                    pugi::xml_document doc; parse(doc, textData, "English texts XML");
                    visit(doc, [&](auto node) { if (std::string(node.name()) == "Text" && node.child("GUID") && node.child("Text")) database["texts"][value(node.child("GUID"))] = value(node.child("Text")); });
                }
                if (!cacheFile.empty()) {
                    auto temporary = cacheFile; temporary += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";
                    try {
                        writeJson(temporary, {{"signature", signature}, {"database", database}});
#ifdef _WIN32
                        if (!MoveFileExW(temporary.c_str(), cacheFile.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                            throw std::runtime_error("Cannot replace database cache");
#else
                        fs::rename(temporary, cacheFile);
#endif
                    }
                    catch (...) { std::error_code error; fs::remove(temporary, error); /* Optional cache. */ }
                }
            }
            if (output == "-") std::cout << database.dump() << '\n';
            else writeJson(output / "database.json", database);
        } else {
            json files = json::array(); size_t matches = 0;
            const auto selected = [&](const std::string& path) {
                return filters.empty() || std::any_of(filters.begin(), filters.end(), [&](const auto& filter) { return std::regex_match(path, filter); });
            };
            std::map<fs::path, size_t> archiveOrder;
            auto listed = source.list([&](const fs::path& archive) {
                if (command == "extract" && archiveOrder.empty()) std::cout << "Scanning RDAs ..." << std::endl;
                archiveOrder.emplace(archive, archiveOrder.size());
            });
            const auto manifestPath = output / extractionManifestName;
            const auto archiveRoot = fs::is_regular_file(sourcePath) ? fs::absolute(sourcePath).parent_path() : fs::absolute(sourcePath);
            ExtractionManifest manifest;
            std::set<std::string> inputs;
            if (command == "extract") {
                // Resolve winners before reordering reads. Keep resident blocks together,
                // and visit payloads in physical order within each archive.
                if (!archiveOrder.empty()) std::stable_sort(listed.begin(), listed.end(), [&](const File& a, const File& b) {
                    if (a.reader != b.reader) return archiveOrder.at(a.archive) < archiveOrder.at(b.archive);
                    return std::tie(a.storageOffset, a.entry->block, a.entry->offset)
                        < std::tie(b.storageOffset, b.entry->block, b.entry->offset);
                });
                if (fs::exists(output) && !fs::is_directory(output)) throw std::runtime_error("Extraction output must be a directory");
                safeOutput(manifestPath);
                if (!archiveOrder.empty()) manifest = ExtractionManifest::load(manifestPath);
                const bool cleanExisting = fs::is_directory(output) && !fs::is_empty(output);
                for (const auto& input : source.inputs()) inputs.insert(key(fs::weakly_canonical(input).generic_u8string()));
                auto deletions = source.deletions();
                std::set<std::string> live;
                for (const auto& file : listed) live.insert(key(file.path));
                for (const auto& [path, file] : manifest.files) if (!live.count(path)) deletions.push_back(file.path);
                if (!std::any_of(listed.begin(), listed.end(), [&](const File& file) { return selected(file.path); }) &&
                    !std::any_of(deletions.begin(), deletions.end(), selected))
                    throw std::runtime_error("No files matched the extraction filters");
                // Preserve ownership for retrying cleanup, but forbid skips after an interrupted run.
                if (!archiveOrder.empty()) {
                    for (const auto& file : listed) if (selected(file.path))
                        manifest.files.emplace(key(file.path), ExtractedFile{file.path, file.archive.lexically_relative(archiveRoot).generic_u8string(), ""});
                    saveManifest(manifestPath, manifest, false);
                }
                else fs::remove(manifestPath);
                for (const auto& path : deletions) {
                    if (!selected(path)) continue;
                    ++matches;
                    manifest.files.erase(key(path));
                    if (!cleanExisting) continue;
                    auto target = (output / fs::u8path(safePath(path))).lexically_normal();
                    safeOutput(target);
                    if (inputs.count(key(target.generic_u8string()))) throw std::runtime_error("Cannot delete source file: " + target.u8string());
                    if (fs::is_directory(target)) throw std::runtime_error("Refusing to delete directory: " + target.u8string());
                    fs::remove(target);
                }
            }
            fs::path currentArchive;
            std::string archiveName, archiveSignature;
            for (const auto& file : listed) {
                if (!selected(file.path)) continue;
                ++matches;
                if (command == "extract") {
                    if (!archiveOrder.empty() && file.archive != currentArchive) {
                        currentArchive = file.archive;
                        std::cout << "Extract " << currentArchive.filename().u8string() << " ..." << std::endl;
                        archiveName = currentArchive.lexically_relative(archiveRoot).generic_u8string();
                        archiveSignature = source.archiveSignature(currentArchive);
                    }
                    if (key(file.path) == extractionManifestName || key(file.path) == std::string(extractionManifestName) + ".tmp")
                        throw std::runtime_error("Archive uses reserved extraction manifest path: " + file.path);
                    const auto target = output / fs::u8path(safePath(file.path));
                    const auto validateTarget = [&]() {
                        const auto status = safeOutput(target);
                        if (inputs.count(key(fs::weakly_canonical(target).generic_u8string())))
                            throw std::runtime_error("Cannot overwrite source file: " + target.u8string());
                        return status;
                    };
                    const auto previous = manifest.files.find(key(file.path));
                    if (previous != manifest.files.end() && previous->second.path != file.path) {
                        const auto oldTarget = output / fs::u8path(safePath(previous->second.path));
                        safeOutput(oldTarget);
                        if (fs::exists(oldTarget) && (!fs::exists(target) || !fs::equivalent(oldTarget, target))) {
                            if (inputs.count(key(fs::weakly_canonical(oldTarget).generic_u8string())) || !fs::is_regular_file(oldTarget))
                                throw std::runtime_error("Cannot remove previous extraction file: " + oldTarget.u8string());
                            fs::remove(oldTarget);
                        }
                    }
                    bool unchanged = !force && manifest.complete && !archiveOrder.empty() && previous != manifest.files.end()
                        && previous->second.archive == archiveName && previous->second.signature == archiveSignature
                        && previous->second.path == file.path;
                    if (unchanged) {
                        const auto status = validateTarget();
                        unchanged = fs::is_regular_file(status.file) && fs::file_size(target) == file.size;
                    }
                    if (!unchanged) {
                        const auto data = source.read(file);
                        const auto status = validateTarget();
                        writeValidated(target, data.data(), data.size(), status);
                    }
                    if (!archiveOrder.empty()) manifest.files[key(file.path)] = {file.path, archiveName, archiveSignature};
                }
                else if (asJson) files.push_back({{"path", file.path}, {"size", file.size}, {"archive", file.archive.u8string()}});
                else std::cout << file.path << '\n';
            }
            if (asJson) std::cout << files.dump() << '\n';
            if (command == "extract") {
                if (!matches) throw std::runtime_error("No files matched the extraction filters");
                if (!archiveOrder.empty()) saveManifest(manifestPath, manifest, true);
                std::cout << "Extraction finished." << std::endl;
            }
        }
        if (!std::cout) throw std::runtime_error("Failed to write stdout");
        return 0;
    } catch (const std::exception& error) { std::cerr << "annomod: " << error.what() << '\n'; return 1; }
}
