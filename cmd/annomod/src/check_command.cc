#include "check_command.h"
#include "check.h"
#include "modloader/engine.h"
#include <algorithm>
#include <functional>
#include <iostream>
#include <memory>
#include <regex>
#include <sstream>
#include <stdexcept>

namespace annocheck {
void Report::add(const std::string& code, const std::string& severity, const fs::path& file,
                 size_t line, const std::string& message) {
    static const std::map<std::string, std::string> messages{
        {"guid-invalid", "Literal asset GUID outside the safe range without a registered reservation"},
        {"guid-personal", "Personal-use asset GUID definition (2001000000–2001009999)"},
        {"creator-missing", "Missing CreatorName when adding non-vanilla assets"},
        {"guid-declaration", "Invalid GuidRanges declaration"},
        {"guid-unregistered", "Unregistered new asset GUID"},
        {"guid-ownership", "New asset GUID outside CreatorName and declared GuidRanges reservations"},
        {"path-format", "Resource path contains uppercase letters or spaces"},
        {"xml-syntax", "Malformed XML"}, {"xml-comment", "Malformed XML"},
        {"modop-type", "Invalid ModOp or XPath"}, {"modop-element", "Invalid ModOp or XPath"},
        {"include-file", "Broken include"}, {"include-path", "Broken include"}, {"include-cycle", "Broken include"},
    };
    auto title = message;
    if (code.rfind("metadata-", 0) == 0) title = "Missing or invalid modinfo.json(c)";
    else if (auto found = messages.find(code); found != messages.end()) title = found->second;
    else if (code == "patch-diagnostic") {
        // Both engines retain these diagnostic phrases; 1800's engine is frozen.
        if (message.find("refusing to modify more than") != std::string::npos)
            title = "Engine mutation target limit exceeded";
        else if (message.find("No matching node") != std::string::npos ||
                 message.find("Speculative path failed to find node") != std::string::npos ||
                 message.find("Nothing matches") != std::string::npos ||
                 message.find("BaseAssetGUID not found") != std::string::npos ||
                 (message.find("ModItem") != std::string::npos && message.find("not found") != std::string::npos))
            title = "Unmatched operation target";
        else if (message.find("Include file missing or empty") != std::string::npos ||
                 message.find("Circular include") != std::string::npos || message.find("Failed to open") != std::string::npos)
            title = "Broken include";
        else if (message.find("Failed to parse:") != std::string::npos)
            title = "Malformed XML";
        else title = "Invalid ModOp or XPath";
    }
    Json diagnostic{{"code", code}, {"severity", severity}, {"file", file.generic_u8string()}, {"line", line}, {"message", title}};
    if (title != message) diagnostic["details"] = message;
    if (std::find(diagnostics.begin(), diagnostics.end(), diagnostic) == diagnostics.end()) diagnostics.push_back(std::move(diagnostic));
}
namespace {
const modloader::Engine& engine(const std::string& game) {
    return game == "1800" ? modloader::modloader7() : game == "117" ? modloader::modloader8() : modloader::modloader2070();
}
bool ignored(const fs::path& path) {
    const auto name = path.filename().u8string();
    return name == ".git" || name == ".modcache" || name == ".vanilla" || name == ".vscode" || name == "tests" || name == "node_modules" || name == "out";
}
bool resource(const fs::path& relative) {
    const auto name = lower(relative.begin()->u8string());
    return name == "data" || name == "addondata" || name == "scripts";
}
std::string assetsPath(const std::string& game) {
    return game == "117" ? "data/base/config/export/assets.xml" : game == "2070" ? "data/config/game/assets.xml" : "data/config/export/main/asset/assets.xml";
}
void metadata(Module& mod, Report& report, const std::string& forcedGame, bool guidRanges) {
    const auto before = report.diagnostics.size();
    std::vector<std::set<std::string>> keys;
    try { mod.info = annobuild::readJson(mod.metadata, [&](int, Json::parse_event_t event, Json& value) {
        if (event == Json::parse_event_t::object_start) keys.emplace_back();
        else if (event == Json::parse_event_t::object_end) keys.pop_back();
        else if (event == Json::parse_event_t::key && !keys.back().insert(value.get<std::string>()).second)
            report.add("metadata-duplicate-key", "error", mod.metadata, 1, "Duplicate JSON property: " + value.get<std::string>());
        return true;
    }); }
    catch (const std::exception& error) { report.add("metadata-json", "error", mod.metadata, 1, error.what()); return; }
    if (!mod.info.is_object()) { report.add("metadata-schema", "error", mod.metadata, 1, "Expected a metadata object."); return; }
    auto anno = mod.info.value("Anno", Json(7));
    if (anno == 7) mod.game = "1800";
    else if (anno == 8) mod.game = "117";
    else if (anno == 5) mod.game = "2070";
    else { report.add("metadata-game", "error", mod.metadata, 1, "Anno must be integer 5, 7 or 8."); return; }
    if (!anno.is_number_integer()) { report.add("metadata-game", "error", mod.metadata, 1, "Anno must be an integer."); return; }
    if (!forcedGame.empty() && mod.game != forcedGame) {
        report.add("metadata-game", "error", mod.metadata, 1, "Metadata game does not match --game " + forcedGame + "."); return;
    }
    if (mod.info.contains("ModID") && mod.info["ModID"].is_string()) mod.id = mod.info["ModID"];
    const auto& schema = rules()["modinfo-schema"];
    std::vector<std::string> errors;
    // Choose the game branch explicitly for useful errors rather than oneOf noise.
    auto checkedInfo = mod.info;
    if (!guidRanges) checkedInfo.erase("GuidRanges");
    checkSchema(checkedInfo, schema["oneOf"][mod.game == "117" ? 1 : 0], schema["definitions"], "$", errors);
    for (const auto& error : errors) report.add("metadata-schema", "error", mod.metadata, 1, error);
    if (mod.id.find_first_not_of(" \t\r\n") == std::string::npos)
        report.add("metadata-id", "error", mod.metadata, 1, "ModID must not be empty.");
    if (mod.game == "2070") {
        if (!mod.info.contains("Anno")) report.add("metadata-game", "error", mod.metadata, 1, "Anno: 5 is mandatory for 2070.");
        if (!mod.info.contains("Version") || !mod.info["Version"].is_string() ||
            !std::regex_match(mod.info["Version"].get<std::string>(), std::regex(R"([0-9]+\.[0-9]+\.[0-9]+)")))
            report.add("metadata-version", "error", mod.metadata, 1, "2070 requires Version in MAJOR.Minor.patch format.");
        for (const auto* key : {"ModDependencies", "Dependencies", "LoadAfterIds"})
            if (mod.info.contains(key) && !mod.info[key].is_null() && !mod.info[key].empty())
                report.add("metadata-unsupported", "error", mod.metadata, 1, "2070 does not support " + std::string{key} + ".");
    }
    mod.valid = errors.empty() && !mod.id.empty() && report.diagnostics.size() == before;
}
std::vector<std::string> dependencies(const Module& mod) {
    std::vector<std::string> result;
    const auto append = [&](const Json& values) {
        if (values.is_array()) for (const auto& item : values) {
            if (item.is_string()) result.push_back(item);
            // oneOf dependency groups are resolved by the caller.
        }
    };
    if (mod.info.contains("ModDependencies")) append(mod.info["ModDependencies"]);
    if (mod.info.contains("Dependencies") && mod.info["Dependencies"].is_object()) {
        if (mod.info["Dependencies"].contains("Require")) append(mod.info["Dependencies"]["Require"]);
    }
    return result;
}
// RAII also restores streams when a target or patch throws; no temporary files.
struct QuietStreams {
    std::ostringstream sink;
    std::streambuf *out, *err;
    QuietStreams() : out(std::cout.rdbuf(sink.rdbuf())), err(std::cerr.rdbuf(sink.rdbuf())) {}
    ~QuietStreams() { std::cout.rdbuf(out); std::cerr.rdbuf(err); }
};
}
}

int checkCommand(int argc, const char** argv) {
    using namespace annocheck;
    std::vector<fs::path> inputs, modsFolders;
    fs::path sourcePath;
    bool json = false, warningsAsErrors = false, literal = false, guidRanges = true;
    std::string game, nested = "all";
    std::set<std::string> options;
    for (int i = 0; i < argc; ++i) {
        std::string arg = argv[i];
        const auto value = [&] {
            if (++i == argc || !*argv[i]) throw std::runtime_error("Missing value for " + arg);
            return std::string{argv[i]};
        };
        if (literal) inputs.push_back(fs::u8path(arg));
        else if (arg == "--") literal = true;
        else if (arg == "--mods") modsFolders.push_back(fs::u8path(value()));
        else if (arg == "--rda" || arg == "--game" || arg == "--nested") {
            if (!options.insert(arg).second) throw std::runtime_error("Duplicate " + arg);
            auto text = value();
            if (arg == "--rda") sourcePath = fs::u8path(text);
            else if (arg == "--game") game = text;
            else nested = text;
        } else if (arg == "--json") json = true;
        else if (arg == "--no-guidranges") guidRanges = false;
        else if (arg == "--warnings-as-errors") warningsAsErrors = true;
        else if (!arg.empty() && arg.front() == '-') throw std::runtime_error("Unknown check option: " + arg);
        else inputs.push_back(fs::u8path(arg));
    }
    if (inputs.empty()) throw std::runtime_error("Specify at least one mod folder or modinfo.json.");
    if (!game.empty() && game != "1800" && game != "117" && game != "2070") throw std::runtime_error("--game must be 1800, 117 or 2070.");
    if (nested != "all" && nested != "author" && nested != "none")
        throw std::runtime_error("--nested must be none, author or all.");
    Report report;
    bool operationalError = false;
    std::map<fs::path, Module> modules;
    std::map<fs::path, std::set<fs::path>> selectedUnder;
    const auto discover = [&](const fs::path& input, bool checked) {
        auto root = fs::weakly_canonical(input);
        if (fs::is_regular_file(root)) {
            if (root.filename() != "modinfo.json" && root.filename() != "modinfo.jsonc")
                throw std::runtime_error("Expected a mod folder or modinfo.json/modinfo.jsonc: " + input.u8string());
            root = root.parent_path();
        }
        if (!fs::is_directory(root)) throw std::runtime_error("Mod folder does not exist: " + input.u8string());
        bool found = false;
        std::map<fs::path, fs::path> anchors;
        const auto addRoot = [&](const fs::path& folder) {
            auto metadataPath = folder / "modinfo.jsonc";
            if (!fs::exists(metadataPath)) metadataPath = folder / "modinfo.json";
            if (fs::is_regular_file(metadataPath)) {
                auto& mod = modules.try_emplace(folder, Module{folder, metadataPath}).first->second;
                mod.checked |= checked;
                auto anchor = folder;
                if (folder != root) for (auto parent = folder.parent_path(); parent != root.parent_path(); parent = parent.parent_path()) {
                    if (anchors.contains(parent)) { anchor = anchors.at(parent); break; }
                    if (parent == parent.parent_path()) break;
                }
                anchors[folder] = anchor;
                if (checked) selectedUnder[folder].insert(anchor);
                found = true;
            }
        };
        addRoot(root);
        for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
            if (it->is_symlink()) { it.disable_recursion_pending(); continue; }
            if (it->is_directory()) {
                if (ignored(it->path())) it.disable_recursion_pending();
                else addRoot(it->path());
            }
        }
        if (checked && !found) report.add("metadata-missing", "error", root / "modinfo.json", 1, "A mod requires modinfo.json or modinfo.jsonc.");
    };
    for (const auto& input : inputs) discover(input, true);
    for (const auto& input : modsFolders) discover(input, false);
    if (nested != "all") {
        std::map<fs::path, std::string> creators;
        const auto creator = [&](const fs::path& path) -> const std::string& {
            auto [entry, inserted] = creators.try_emplace(path);
            if (inserted) try {
                const auto info = annobuild::readJson(modules.at(path).metadata);
                if (info.contains("CreatorName") && info["CreatorName"].is_string())
                    entry->second = creatorKey(info["CreatorName"]);
            } catch (const std::exception&) { /* Missing or invalid names do not establish authorship. */ }
            return entry->second;
        };
        for (auto& [path, mod] : modules) {
            mod.checked = false;
            for (const auto& anchor : selectedUnder[path])
                if (path == anchor || (nested == "author" && !creator(anchor).empty() && creator(path) == creator(anchor))) {
                    mod.checked = true;
                    break;
                }
        }
    }
    std::map<std::string, std::vector<fs::path>> identities;
    for (auto& [root, mod] : modules) {
        Report details;
        metadata(mod, details, mod.checked ? game : "", guidRanges);
        if (mod.checked && !details.diagnostics.empty()) {
            std::string message = "Invalid modinfo:";
            for (const auto& diagnostic : details.diagnostics) message += "\n" + diagnostic.value("details", diagnostic["message"].get<std::string>());
            report.add("metadata-invalid", "error", mod.metadata, 1, message);
        }
        if (mod.valid) identities[mod.id].push_back(root);
    }
    std::unique_ptr<gamedata::Source> source;
    if (!sourcePath.empty()) source = std::make_unique<gamedata::Source>(sourcePath);
    std::map<std::string, Json> registries;
    std::map<std::string, std::set<long long>> baselines;
    std::set<std::string> baselineAvailable;
    Json provenance = rules()["provenance"];
    provenance.erase("guidRanges");
    provenance.erase("guidPolicySpecSha256");
    for (const auto* filename : {"1800.json", "117.json"}) provenance["files"].erase(filename);
    provenance["guidRanges"] = Json::object();
    size_t modCount = 0;
    for (auto& [root, mod] : modules) {
        if (!mod.checked) continue;
        ++modCount;
        std::vector<std::string> invalidPaths;
        for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
            const auto file = it->path();
            if (it->is_directory() && (ignored(file) || modules.contains(file))) { it.disable_recursion_pending(); continue; }
            if (it->is_symlink()) {
                report.complete = false;
                report.add("file-skipped", "info", file, 1, "Symlink content is not checked.");
                it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file()) continue;
            const auto relative = file.lexically_relative(root);
            const auto name = relative.generic_u8string();
            if (resource(relative) && (name != lower(name) || name.find(' ') != std::string::npos)) invalidPaths.push_back(name);
            if (lower(file.extension().u8string()) == ".xml") mod.files.push_back(file);
        }
        if (!invalidPaths.empty()) {
            std::sort(invalidPaths.begin(), invalidPaths.end());
            std::string message = "Resource paths must be lowercase and contain no spaces:";
            for (const auto& path : invalidPaths) message += "\n" + path;
            report.add("path-format", "warning", mod.root, 1, message);
        }
        std::sort(mod.files.begin(), mod.files.end());
        if (mod.game.empty()) { report.complete = false; continue; }
        std::map<fs::path, std::string> xml;
        std::map<fs::path, std::vector<fs::path>> includes;
        std::vector<fs::path> patches;
        std::set<fs::path> invalidFiles;
        const auto loadXml = [&](const fs::path& file) {
            std::string text;
            try { text = annobuild::readFile(file); }
            catch (const std::exception& error) {
                operationalError = true; report.complete = false;
                report.add("file-read", "info", file, 1, error.what()); invalidFiles.insert(file); return;
            }
            pugi::xml_document doc;
            auto parsed = doc.load_buffer(text.data(), text.size(), pugi::parse_default | pugi::parse_comments);
            if (!parsed) {
                report.add("xml-syntax", "warning", file, lineAt(text, parsed.offset), parsed.description());
                invalidFiles.insert(file); report.complete = false; return;
            }
            xml[file] = text;
            const auto before = report.diagnostics.size();
            checkXml(mod, file, doc, text, report);
            for (size_t i = before; i < report.diagnostics.size(); ++i) {
                const std::string code = report.diagnostics[i]["code"];
                if (code == "xml-comment" || code == "include-file" || code == "include-path" || code == "modop-type" || code == "modop-element") invalidFiles.insert(file);
            }
            auto& children = includes[file];
            if (std::string_view(doc.document_element().name()) == "ModOps") {
                const auto collect = [&](const auto& self, pugi::xml_node node) -> void {
                    const std::string_view kind = node.name();
                    if (kind == "Include") {
                        auto name = std::string{node.attribute("File").as_string()};
                        std::replace(name.begin(), name.end(), '\\', '/');
                        if (!name.empty()) children.push_back(fs::weakly_canonical(name.front() == '/' ? mod.root / name.substr(1) : file.parent_path() / fs::u8path(name)));
                    } else if (kind == "ModOps" || kind == "Group")
                        for (auto child : node.children()) self(self, child);
                };
                collect(collect, doc.document_element());
                if (resource(file.lexically_relative(mod.root)) && lower(file.stem().extension().u8string()) != ".include") patches.push_back(file);
            }
        };
        for (const auto& file : mod.files) loadXml(file);
        // Load includes of any extension without reading outside this mod.
        std::set<fs::path> active, included;
        std::map<fs::path, std::pair<size_t, bool>> visited;
        const auto visit = [&](const auto& self, const fs::path& file, size_t depth) -> bool {
            if (depth > 32 || active.contains(file)) {
                report.add("include-cycle", "warning", file, 1, "Include cycle or nesting beyond 32 levels."); return false;
            }
            const auto relative = file.lexically_relative(mod.root);
            if (relative.empty() || *relative.begin() == ".." || !fs::is_regular_file(file)) return false;
            if (visited.contains(file) && visited.at(file).first >= depth) return visited.at(file).second;
            if (!xml.contains(file) && !invalidFiles.contains(file)) loadXml(file);
            if (invalidFiles.contains(file)) return false;
            active.insert(file);
            bool valid = true;
            for (const auto& child : includes[file]) { included.insert(child); valid &= self(self, child, depth + 1); }
            active.erase(file);
            visited[file] = {depth, valid};
            return valid;
        };
        std::map<fs::path, bool> patchValidity;
        // loadXml may append patches when it discovers an included XML helper.
        for (size_t i = 0; i < patches.size(); ++i) { const auto file = patches[i]; patchValidity[file] = visit(visit, file, 0); }
        // Resolve context without producing dependency, load-order or cross-mod findings.
        std::vector<fs::path> prerequisites;
        std::set<fs::path> done, resolving;
        bool contextComplete = true;
        const auto resolve = [&](const auto& self, const Module& dependency) -> void {
            if (done.contains(dependency.root)) return;
            if (!dependency.valid || !resolving.insert(dependency.root).second) { contextComplete = false; return; }
            const auto byId = [&](const std::string& name) {
                if (name == "*") return;
                auto found = identities.find(name);
                if (found == identities.end() || found->second.size() != 1) { contextComplete = false; return; }
                const auto& candidate = modules.at(found->second.front());
                if (candidate.game != mod.game) { contextComplete = false; return; }
                self(self, candidate);
            };
            for (const auto& name : dependencies(dependency)) byId(name);
            if (dependency.info.contains("Dependencies") && dependency.info["Dependencies"].is_object() &&
                dependency.info["Dependencies"].contains("Require") && dependency.info["Dependencies"]["Require"].is_array())
                for (const auto& group : dependency.info["Dependencies"]["Require"]) if (group.is_object() && group.contains("oneOf") && group["oneOf"].is_array()) {
                    bool found = false;
                    for (const auto& name : group["oneOf"]) if (name.is_string() && identities.contains(name.get<std::string>())) {
                        byId(name); found = true; break;
                    }
                    if (!found) contextComplete = false;
                }
            resolving.erase(dependency.root);
            done.insert(dependency.root);
            if (dependency.root != mod.root) prerequisites.push_back(dependency.root);
        };
        resolve(resolve, mod);
        for (const auto& file : patches) {
            if (included.contains(file)) continue;
            ++report.patches;
            if (!source || !mod.valid || !patchValidity[file] || !contextComplete) {
                report.complete = false;
                report.add("patch-skipped", "info", file, 1,
                    !source ? "Patch application needs --rda." : !contextComplete ? "Patch application lacks complete prerequisite context." : "Patch application skipped because metadata, XML or includes are invalid.");
                continue;
            }
            auto target = file.lexically_relative(mod.root);
            if (target.stem().extension() == ".cfg" || target.stem().extension() == ".fc" || target.filename() == "export.bin.xml") target.replace_extension();
            try {
                auto bytes = source->read(target.generic_u8string());
                modloader::Request request;
                request.targetPath = target;
                request.readTarget = [bytes = std::move(bytes)] { return bytes; };
                request.patchPath = file;
                request.modPaths = {mod.root};
                request.prepatchPaths = prerequisites;
                request.readModInfo = [&](const fs::path& path) { return modules.at(fs::weakly_canonical(path)).info.dump(); };
                request.skipOutput = true;
                request.contentDiagnosticsOnly = true;
                bool diagnosed = false;
                request.diagnostic = [&](bool, const std::string& message) {
                    diagnosed = true;
                    report.add("patch-diagnostic", "warning", file, 1, message);
                };
                std::ostringstream unused;
                int result;
                { QuietStreams quiet; result = engine(mod.game).execute(request, "", unused); }
                ++report.checked;
                if (result && !diagnosed) report.add("patch-diagnostic", "warning", file, 1, "Patch application failed.");
            } catch (const std::exception& error) {
                report.complete = false;
                report.add("patch-skipped", "info", file, 1, error.what());
            }
        }
        if (!guidRanges) {
            report.complete = false;
            report.add("guid-skipped", "info", mod.metadata, 1, "GUID registry checks disabled by --no-guidranges.");
            continue;
        }
        if (!registries.contains(mod.game)) {
            // Null remembers failures so each registry is requested at most once per run.
            registries[mod.game] = nullptr;
            if (mod.game == "1800" || mod.game == "117") try {
                registries[mod.game] = downloadGuidRegistry(mod.game);
                provenance["guidRanges"][mod.game] = registries[mod.game]["provenance"];
            } catch (const std::exception& error) {
                operationalError = true;
                provenance["guidRanges"][mod.game] = {{"error", error.what()}};
            }
        }
        if (registries[mod.game].is_null()) {
            report.complete = false;
            report.add("guid-skipped", "info", mod.metadata, 1, "Current GUID registry unavailable; registry checks skipped.");
            continue;
        }
        if (source && !baselines.contains(mod.game)) {
            auto& ids = baselines[mod.game];
            try {
                auto bytes = source->read(assetsPath(mod.game), true);
                pugi::xml_document doc;
                if (!bytes.empty() && doc.load_buffer(bytes.data(), bytes.size())) {
                    baselineAvailable.insert(mod.game);
                    for (auto node : doc.select_nodes("//Asset/Values/Standard/GUID")) ids.insert(node.node().text().as_llong());
                }
            } catch (const std::exception&) { /* Report missing baseline as coverage below. */ }
        }
        checkGuids(mod, xml, baselines[mod.game], baselineAvailable.contains(mod.game), registries[mod.game], report);
    }
    std::sort(report.diagnostics.begin(), report.diagnostics.end(), [](const auto& a, const auto& b) {
        return std::make_tuple(a["file"].template get<std::string>(), a["line"].template get<size_t>(), a["code"].template get<std::string>(), a["message"].template get<std::string>()) <
               std::make_tuple(b["file"].template get<std::string>(), b["line"].template get<size_t>(), b["code"].template get<std::string>(), b["message"].template get<std::string>());
    });
    size_t errors = 0, warnings = 0;
    for (const auto& diagnostic : report.diagnostics) {
        errors += diagnostic["severity"] == "error";
        warnings += diagnostic["severity"] == "warning";
        if (!json) {
            std::cerr << diagnostic["file"].get<std::string>() << ':' << diagnostic["line"] << ": [" << diagnostic["severity"].get<std::string>() << "] " << diagnostic["code"].get<std::string>() << ": " << diagnostic["message"].get<std::string>() << '\n';
            if (diagnostic.contains("details")) std::cerr << diagnostic["details"].get<std::string>() << '\n';
        }
    }
    Json summary{{"errors", errors}, {"warnings", warnings}, {"patches", report.patches}, {"checked", report.checked}, {"complete", report.complete}, {"operationalError", operationalError}};
    if (json) std::cout << Json{{"formatVersion", 1}, {"diagnostics", report.diagnostics}, {"summary", summary}, {"rules", provenance}}.dump() << '\n';
    else std::cerr << "Checked " << modCount << " mod(s), " << report.checked << '/' << report.patches << " patches; " << errors << " error(s), " << warnings << " warning(s)" << (report.complete ? ".\n" : "; some checks skipped.\n");
    return operationalError ? 2 : errors || (warningsAsErrors && warnings) ? 1 : 0;
}
