#include "internal.h"
#include "libs/annocodec/fc.h"
#include "modloader/engine.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>

namespace annobuild {
namespace {
std::string text(const Json& value, const char* key, const std::string& fallback = "") {
    if (!value.contains(key) || value[key].is_null()) return fallback;
    if (!value[key].is_string()) throw std::runtime_error(std::string(key) + " must be a string");
    return value[key].get<std::string>();
}
fs::path normalizedPath(const fs::path& path) { return fs::weakly_canonical(fs::absolute(path)); }
std::string replace(std::string value, const std::string& key, const std::string& replacement) {
    size_t offset = 0;
    while ((offset = value.find(key, offset)) != std::string::npos) { value.replace(offset, key.size(), replacement); offset += replacement.size(); }
    return value;
}
void safeName(const std::string& name) {
    if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\:\0", 0, 4) != std::string::npos)
        throw std::runtime_error("Invalid mod folder name: " + name);
}
std::string basename(std::string name) {
    name = name.substr(0, name.find_first_of("?#")); std::replace(name.begin(), name.end(), '\\', '/');
    while (!name.empty() && name.back() == '/') name.pop_back();
    name = name.substr(name.find_last_of('/') == std::string::npos ? 0 : name.find_last_of('/') + 1);
    if (name.size() >= 4 && name.substr(name.size() - 4) == ".zip") name.resize(name.size() - 4);
    return name;
}
bool url(const std::string& value) { return value.rfind("https://", 0) == 0 || value.rfind("http://", 0) == 0; }
fs::path metadataPath(fs::path input) {
    if (fs::is_directory(input)) {
        if (fs::is_regular_file(input / "modinfo.jsonc")) return input / "modinfo.jsonc";
        return input / "modinfo.json";
    }
    auto name = input.filename().u8string();
    if (name != "modinfo.json" && name != "modinfo.jsonc") throw std::runtime_error("Expected a mod folder or modinfo.json/jsonc: " + input.u8string());
    return input;
}
struct Mod {
    fs::path root, metadata;
    Json json;
    std::string game, name, id;
    std::vector<std::string> bundles;
};
void validateReadme(const Mod& mod) {
    const auto path = mod.root / "README.md";
    if (!fs::is_regular_file(path)) throw std::runtime_error("Missing README.md: " + path.u8string());
    const auto version = text(mod.json, "Version");
    if (version.empty()) throw std::runtime_error("README validation requires a nonempty Version: " + mod.metadata.u8string());
    auto readme = readFile(path);
    if (readme.rfind("\xef\xbb\xbf", 0) == 0) readme.erase(0, 3);
    std::istringstream input(readme);
    const std::regex heading("^ {0,3}(#{1,6})[ \\t]+(.*?)[ \\t]*#*[ \\t]*$");
    const std::regex fencePattern("^ {0,3}(`{3,}|~{3,})");
    std::string line, fence, chapter;
    size_t level = 0;
    bool found = false;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::smatch match;
        if (std::regex_search(line, match, fencePattern)) {
            const auto marker = match[1].str();
            if (fence.empty()) fence = marker;
            else if (marker[0] == fence[0] && marker.size() >= fence.size()) fence.clear();
        } else if (fence.empty() && std::regex_match(line, match, heading)) {
            const auto depth = match[1].length();
            if (found && depth <= level) break;
            if (!found) {
                auto title = match[2].str();
                if (!title.empty() && title[0] == '[') title.erase(0, 1);
                if (!title.empty() && title[0] == 'v') title.erase(0, 1);
                if (title.compare(0, version.size(), version) == 0 &&
                    (title.size() == version.size() || title[version.size()] == ']' || title[version.size()] == ' ' || title[version.size()] == '\t')) {
                    found = true; level = depth; continue;
                }
            }
        }
        if (found) chapter += line + '\n';
    }
    if (!found || chapter.find_first_not_of(" \t\r\n") == std::string::npos)
        throw std::runtime_error("README.md requires a nonempty version chapter for " + version +
                                 " (for example ## " + version + "): " + path.u8string());
}
std::string asciiLower(std::string value) {
    for (auto& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return value;
}
std::string zipFilename(const Mod& mod, const std::string& pattern) {
    std::string result;
    for (size_t i = 0; i < pattern.size();) {
        if (pattern[i] == '}') throw std::runtime_error("Unmatched } in ZIP template");
        if (pattern[i] != '{') { result += pattern[i++]; continue; }
        auto end = pattern.find('}', i + 1);
        if (end == std::string::npos) throw std::runtime_error("Unmatched { in ZIP template");
        auto key = pattern.substr(i + 1, end - i - 1);
        if (key == "id") result += mod.id;
        else if (key == "version") {
            auto version = text(mod.json, "Version");
            if (version.empty()) throw std::runtime_error("ZIP {version} requires a nonempty Version: " + mod.metadata.u8string());
            result += version;
        } else if (key == "name") {
            std::string name;
            if (mod.json.contains("ModName") && mod.json["ModName"].is_object()) name = text(mod.json["ModName"], "English");
            if (name.empty()) name = mod.id;
            auto suffix = name.find(" (Jakob)");
            if (suffix != std::string::npos) name.erase(suffix, 8);
            name = replace(name, " ", "-");
            name.erase(std::remove_if(name.begin(), name.end(), [](char c) { return c == ',' || c == '\''; }), name.end());
            result += name;
        } else throw std::runtime_error("Unknown ZIP placeholder: {" + key + "}");
        i = end + 1;
    }
    auto lower = asciiLower(result);
    if (result.empty() || result.back() == '.' || result.back() == ' ' ||
        result.find_first_of("/\\<>:\"|?*") != std::string::npos ||
        std::any_of(result.begin(), result.end(), [](unsigned char c) { return c < 32 || c == 127; }) ||
        lower.size() < 5 || lower.substr(lower.size() - 4) != ".zip")
        throw std::runtime_error("ZIP template must produce a safe .zip filename: " + result);
    auto stem = lower.substr(0, lower.find('.'));
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
        (stem.size() == 4 && (stem.substr(0, 3) == "com" || stem.substr(0, 3) == "lpt") && stem[3] >= '1' && stem[3] <= '9'))
        throw std::runtime_error("Reserved ZIP filename: " + result);
    return result;
}
void validateOutput(const Request& request, const fs::path& root, const Json& generated) {
    if (!request.validate) return;
    std::vector<fs::path> files;
    for (auto item = generated.begin(); item != generated.end(); ++item) files.push_back(fs::u8path(item.key()));
    request.validate(root, files);
}
Mod readMod(const fs::path& input) {
    Mod mod; mod.metadata = metadataPath(input); mod.root = normalizedPath(mod.metadata.parent_path());
    mod.json = readJson(mod.metadata);
    if (!mod.json.is_object()) throw std::runtime_error("Invalid mod metadata: " + mod.metadata.u8string());
    if (mod.json.contains("src")) throw std::runtime_error("The `src` setting is no longer supported; move source files into the mod folder and remove `src`");
    if (mod.json.contains("Development") && !mod.json["Development"].is_object()) throw std::runtime_error("Development must be an object");
    const Json development = mod.json.value("Development", Json::object());
    mod.id = text(mod.json, "ModID", mod.root.filename().u8string()); safeName(mod.id);
    mod.game = "1800";
    if (mod.json.contains("Anno")) {
        const auto& game = mod.json["Anno"];
        if (game == 5 || game == "5" || game == 2070 || game == "2070") mod.game = "2070";
        else if (game == 8 || game == "8") mod.game = "117";
        else if (game != 7 && game != "7") throw std::runtime_error("Anno must be 5 (2070), 7 (1800), or 8 (117)");
    } else if (mod.json.contains("Game")) {
        throw std::runtime_error("Use Anno: 5 instead of Game for Anno 2070");
    } else if (fs::exists(mod.root / "data/base/config")) mod.game = "117";
    if (mod.game == "2070") {
        if (!mod.json.contains("ModID") || !mod.json["ModID"].is_string() ||
            mod.json["ModID"].get<std::string>().find_first_not_of(" \t\r\n") == std::string::npos)
            throw std::runtime_error("Anno 2070 requires a non-empty ModID");
        static const std::regex version_pattern{R"([0-9]+\.[0-9]+\.[0-9]+)"};
        if (!mod.json.contains("Version") || !mod.json["Version"].is_string() ||
            !std::regex_match(mod.json["Version"].get<std::string>(), version_pattern))
            throw std::runtime_error("Anno 2070 requires Version in MAJOR.Minor.patch format");
    }
    auto english = [&](const char* key) {
        return mod.json.contains(key) && mod.json[key].is_object() ? text(mod.json[key], "English") : std::string();
    };
    auto englishName = english("ModName"), category = english("Category");
    mod.name = englishName.empty() ? mod.root.filename().u8string() : "[" + (category.empty() ? "undefined" : category) + "] " + englishName;
    if (mod.game == "2070") mod.name = mod.id;
    auto addBundle = [&](const Json& value) {
        if (!value.is_string() || value.get<std::string>().empty()) throw std::runtime_error("Bundle entries must be nonempty strings");
        auto entry = value.get<std::string>();
        if (std::find(mod.bundles.begin(), mod.bundles.end(), entry) == mod.bundles.end()) mod.bundles.push_back(entry);
    };
    Json bundles = development.value("Bundle", mod.json.value("bundle", Json::array()));
    if (!bundles.is_array() && !bundles.is_object()) throw std::runtime_error("Bundle must be an array or object");
    for (const auto& entry : bundles) addBundle(entry);
    Json* required = nullptr;
    if (mod.game == "117") {
        if (mod.json.contains("Dependencies")) {
            if (!mod.json["Dependencies"].is_object()) throw std::runtime_error("Dependencies must be an object");
            if (mod.json["Dependencies"].contains("Require")) required = &mod.json["Dependencies"]["Require"];
        }
    } else if (mod.json.contains("ModDependencies")) required = &mod.json["ModDependencies"];
    if (mod.game == "2070") {
        for (const auto* key : {"ModDependencies", "Dependencies", "LoadAfterIds"})
            if (mod.json.contains(key) && !mod.json[key].is_null() && !mod.json[key].empty())
                throw std::runtime_error("Anno 2070 runtime dependency ordering is not implemented");
        if (!mod.bundles.empty()) throw std::runtime_error("Anno 2070 runtime packages do not support nested bundles");
    }
    if (required) {
        if (required->is_null()) {
            std::cerr << mod.metadata.u8string() << ": [warning] "
                << (mod.game == "117" ? "Dependencies.Require" : "ModDependencies")
                << " is null; using an empty dependency list.\n";
            *required = Json::array();
        }
        if (!required->is_array()) throw std::runtime_error("Required dependencies must be an array");
        for (auto& dependency : *required) {
            if (!dependency.is_string()) throw std::runtime_error("Dependencies must be strings");
            auto value = dependency.get<std::string>();
            if (url(value) || (!value.empty() && value[0] == '.')) { addBundle(value); dependency = basename(value); safeName(dependency.get<std::string>()); }
        }
    }
    return mod;
}
Json defaultConverters() {
    return Json::array({
        {{"action", "cf7"}, {"pattern", "{data,products,shared}/**/*.cf7"}},
        {{"action", "rdpxml"}, {"pattern", "{data,products,shared}/**/*.rdp.xml"}},
        {{"action", "gltf"}, {"pattern", "{data,products,shared}/**/!(propsonly)*.gltf"}, {"lods", 5}, {"changePath", "rdm"}, {"animPath", "anim"}, {"plantPattern", ".*(_field|_tree|_field).gltf"}},
        {{"action", "cfgyaml"}, {"pattern", "{data,products,shared}/**/*.cfg.yaml"}},
        {{"action", "texture"}, {"pattern", "{data,products,shared}/**/*_{diff,norm,height,metal,mask,rga,r_a,r_a+b}.png"}, {"lods", 3}, {"changePath", "maps"}},
        {{"action", "texture"}, {"pattern", "{data,products,shared}/**/icon*.png"}, {"lods", 3}, {"icon", true}},
        {{"action", "assets"}}, {{"action", "modinfo"}}
    });
}
void metadata(Context& context, Json json, const Json& options) {
    for (const auto* key : {"Development", "converter", "src", "out", "bundle"}) json.erase(key);
    for (const auto* field : {"Category", "ModName", "Description"}) {
        if (!json.contains(field) || json[field].is_null()) json[field] = Json::object();
        if (!json[field].is_object()) throw std::runtime_error(std::string(field) + " must be an object");
    }
    if (!json["Description"].contains("English") || json["Description"]["English"].is_null()) json["Description"]["English"] = "file::README.md";
    for (const auto* language : {"Chinese", "French", "German", "Italian", "Japanese", "Korean", "Polish", "Russian", "Spanish", "Taiwanese"})
        for (const auto* field : {"Category", "ModName", "Description"})
            if ((!json[field].contains(language) || json[field][language].is_null()) && json[field].contains("English")) json[field][language] = json[field]["English"];
    if (options.value("content_en", false)) writeFile(context.output / "content_en.txt", text(json["Description"], "English"));
    for (auto& description : json["Description"]) if (description.is_string()) { auto value = description.get<std::string>(); value.erase(std::remove(value.begin(), value.end(), '\r'), value.end()); description = value; }
    if (fs::exists(context.source / "base64.jpg")) json["Image"] = "data:image/jpeg;base64," + base64(readFile(context.source / "base64.jpg"));
    writeFile(context.output / "modinfo.json", json.dump(2));
}
std::string fixtureText(const fs::path& file) {
    std::istringstream input(readFile(file)); std::string line, result;
    while (std::getline(input, line)) {
        auto first = line.find_first_not_of(" \t\r"), last = line.find_last_not_of(" \t\r");
        if (first != std::string::npos) result += line.substr(first, last - first + 1) + '\n';
    }
    return result;
}
void fixtures(Context& context, const std::string& game) {
    checkCancelled();
    auto folder = context.source / "tests";
    if (!fs::is_directory(folder)) return;
    auto inputs = selectFiles(folder, "**/*-input.xml");
    if (inputs.empty()) return;
    auto assets = context.output / (game == "2070" ? "data/config/game/assets.xml" : game == "117" ? "data/base/config/export/assets.xml" : "data/config/export/main/asset/assets.xml");
    if (!fs::exists(assets)) throw std::runtime_error("Cannot find assets.xml for build tests");
    for (const auto& input : inputs) {
        checkCancelled();
        auto relative = input.generic_u8string(); relative.replace(relative.size() - 10, 10, "-expectation.xml");
        auto expectation = folder / fs::u8path(relative);
        modloader::Request request; request.targetPath = folder / input; request.patchPath = assets;
        request.modPaths = {context.output}; request.outputFile = context.cache / "tests" / input;
        std::ostringstream output;
        auto& engine = game == "2070" ? modloader::modloader2070() : game == "117" ? modloader::modloader8() : modloader::modloader7();
        int status = engine.execute(request, "", output);
        writeFile(request.outputFile, output.str());
        if (status || fixtureText(expectation) != fixtureText(request.outputFile))
            throw std::runtime_error("Build test failed: " + input.generic_u8string() + "; result: " + request.outputFile.u8string());
        context.log("Test " + input.generic_u8string() + " OK");
    }
}
struct Session {
    const Request& request;
    std::set<fs::path> active, inputs, excluded;
    std::vector<std::pair<fs::path, fs::path>> vanilla;
    std::set<fs::path> snapshotRoots;
    std::vector<fs::path> refreshableAssets;
};
void buildMod(Session& session, const Mod& mod, const fs::path& output, const fs::path& rda) {
    checkCancelled();
    if (!session.active.insert(mod.root).second) throw std::runtime_error("Bundle cycle at " + mod.root.u8string());
    session.inputs.insert(mod.root);
    if (normalizedPath(rda) != normalizedPath(mod.root / ".vanilla")) session.snapshotRoots.insert(mod.root / ".vanilla");
    Context context{mod.root, output, mod.root / ".modcache", rda,
        [&](const fs::path& path) {
            auto full = normalizedPath(path); session.inputs.insert(full);
            if (!rda.empty() && normalizedPath(rda) != normalizedPath(mod.root / ".vanilla") && contained(full, normalizedPath(rda)) && fs::is_regular_file(full))
                session.vanilla.emplace_back(full, mod.root / ".vanilla" / full.lexically_relative(normalizedPath(rda)));
        },
        [&](const std::string& tool) {
            auto executable = resolveTool(tool, tool == "rdm4" ? session.request.rdm4 : session.request.annotex);
            session.inputs.insert(executable); return executable;
        },
        [](const std::string& message) { std::cout << message << '\n'; }};
    fs::create_directories(output); fs::create_directories(context.cache);
    const bool custom = mod.json.contains("converter");
    Json converters;
    if (custom) {
        converters = mod.json["converter"];
        if (!converters.is_array()) throw std::runtime_error("converter must be an array");
        converters.push_back({{"action", "assets"}});
    } else if (mod.game == "2070") converters = Json::array({{{"action", "assets"}}});
    else converters = defaultConverters();
    std::set<fs::path> children;
    const auto excluded = [&](const fs::path& path) {
        for (const auto& root : session.excluded) if (contained(path, root)) return true;
        return false;
    };
    {
        // Nested mods are finished trees, copied without running build rules.
        for (const auto& file : selectFiles(mod.root, "**/modinfo.{json,jsonc}")) {
            checkCancelled();
            const auto root = (mod.root / file).parent_path();
            if (root == mod.root || excluded(root) || *file.begin() == "tests") continue;
            children.insert(root);
        }
        const auto allChildren = children;
        for (const auto& child : allChildren)
            for (const auto& other : allChildren)
                if (child != other && contained(child, other)) { children.erase(child); break; }
        if (mod.game == "2070" && !children.empty())
            throw std::runtime_error("Anno 2070 runtime packages do not support nested mods");
    }
    const auto owned = [&](const fs::path& file) {
        const auto path = mod.root / file;
        if (excluded(path)) return false;
        for (const auto& root : children) if (contained(path, root)) return false;
        return true;
    };
    if (!custom) {
        // Copy ready-to-use files first so converted outputs take precedence.
        std::set<fs::path> sources;
        for (const auto& entry : converters) {
            const auto action = text(entry, "action"), pattern = text(entry, "pattern");
            if (pattern.empty() || (action == "texture" && entry.value("icon", false))) continue;
            for (const auto& file : selectFiles(mod.root, pattern)) sources.insert(file);
        }
        for (const auto& file : selectFiles(mod.root, "**/*")) {
            checkCancelled();
            if (!owned(file) || file == "modinfo.jsonc" || *file.begin() == "tests") continue;
            if (sources.contains(file) && !matchesGlob(file.generic_u8string(), "**/icon*.png")) continue;
            writeFile(output / file, readFile(mod.root / file));
        }
    }
    for (const auto& entry : converters) {
        checkCancelled();
        if (!entry.is_object()) throw std::runtime_error("Converter entries must be objects");
        auto action = text(entry, "action"), pattern = text(entry, "pattern");
        context.log(action + (pattern.empty() ? "" : ": " + pattern));
        auto files = pattern.empty() ? std::vector<fs::path>() : selectFiles(mod.root, pattern);
        files.erase(std::remove_if(files.begin(), files.end(), [&](const auto& path) { return !owned(path); }), files.end());
        if (action == "static") for (const auto& file : files) { checkCancelled(); writeFile(output / file, readFile(mod.root / file)); }
        else if (action == "cf7") for (const auto& file : files) { checkCancelled(); auto target = file; target.replace_extension(".fc"); writeFile(output / target, annocodec::encodeFc(xmlCrlf(readFile(mod.root / file)))); }
        else if (action == "cfgyaml") convertCfgYaml(context, files, entry);
        else if (action == "rdpxml") convertRdp(context, files, entry);
        else if (action == "gltf") convertGltf(context, files, entry);
        else if (action == "texture") convertTexture(context, files, entry);
        else if (action == "modinfo") { if (mod.game != "2070") metadata(context, mod.json, entry); }
        else if (action == "assets") {
            const std::vector<fs::path> paths = mod.game == "2070"
                ? std::vector<fs::path>{"data/config/game/assets_.xml", "addondata/config/game/assets_.xml"}
                : std::vector<fs::path>{"data/config/export/main/asset/assets_.xml"};
            for (const auto& path : paths) if (owned(path) && fs::exists(mod.root / path)) {
                auto target = output / path.parent_path() / "assets.xml";
                auto content = readFile(mod.root / path);
                if (session.request.refreshAssets) {
                    content += "\r<!-- force cache refresh: " + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + " -->\r";
                    session.refreshableAssets.push_back(target);
                }
                writeFile(target, content); fs::remove(output / path);
            }
        } else throw std::runtime_error("Unknown converter action: " + action);
        checkCancelled();
    }
    for (const auto& bundle : mod.bundles) {
        checkCancelled();
        if (bundle[0] == '.') {
            const auto source = normalizedPath(mod.root / fs::u8path(bundle));
            // A bundle already inside the mod is part of its finished tree.
            if (source != mod.root && contained(source, mod.root) && fs::is_regular_file(metadataPath(source))) continue;
            auto child = readMod(source);
            auto folder = fs::u8path(basename(bundle)); safeName(folder.u8string());
            if (fs::exists(output / folder)) throw std::runtime_error("Bundle destination collision: " + folder.u8string());
            buildMod(session, child, output / folder, child.root / ".vanilla");
        } else if (url(bundle)) {
            auto directory = context.cache / "downloads"; fs::create_directories(directory);
            auto filename = fingerprintText(bundle); std::replace(filename.begin(), filename.end(), ':', '-');
            auto archive = directory / (filename + ".zip");
            if (!fs::exists(archive)) {
                auto temporary = archive; temporary += ".partial";
                try { context.log("Download " + bundle); context.log(runProcess("curl", {"--fail", "--location", "--output", temporary.u8string(), "--", bundle})); fs::rename(temporary, archive); }
                catch (...) { fs::remove(temporary); throw; }
            }
            context.depend(archive);
            extractZip(archive, output);
            checkCancelled();
        } else throw std::runtime_error("Bundle must be a relative mod path or HTTP(S) ZIP URL: " + bundle);
    }
    if (!mod.bundles.empty()) {
        std::vector<std::pair<fs::path, fs::path>> renames;
        for (const auto& directory : fs::directory_iterator(output)) {
            if (!directory.is_directory()) continue;
            auto info = metadataPath(directory.path());
            if (!fs::exists(info)) continue;
            auto json = readJson(info); auto id = text(json, "ModID");
            if (!id.empty()) { safeName(id); if (directory.path().filename() != fs::u8path(id)) renames.emplace_back(directory.path(), output / fs::u8path(id)); }
        }
        for (const auto& entry : renames) {
            if (fs::exists(entry.second)) throw std::runtime_error("Bundled ModID collision: " + entry.second.filename().u8string());
            fs::rename(entry.first, entry.second);
            for (auto& path : session.refreshableAssets) if (contained(path, entry.first)) path = entry.second / path.lexically_relative(entry.first);
        }
    }
    for (const auto& root : children) {
        const auto destination = output / root.lexically_relative(mod.root);
        if (fs::exists(destination)) throw std::runtime_error("Nested mod destination collision: " + destination.u8string());
        for (const auto& file : selectFiles(root, "**/*")) {
            checkCancelled();
            if (!excluded(root / file)) writeFile(destination / file, readFile(root / file));
        }
    }
    if (mod.game == "2070") {
        auto json = mod.json;
        json.erase("Game");
        json["Anno"] = 5;
        json["ModID"] = mod.id;
        metadata(context, std::move(json), Json::object());
        fs::remove(output / "modinfo.jsonc");
    }
    fixtures(context, mod.game);
    session.active.erase(mod.root);
}
void safeDestination(const fs::path& root, const fs::path& relative) {
    if (relative.empty() || relative.is_absolute()) throw std::runtime_error("Invalid output path");
    for (const auto& part : relative) if (part == "..") throw std::runtime_error("Invalid output path");
    fs::path path = root;
    if (fs::is_symlink(fs::symlink_status(root))) throw std::runtime_error("Symlink output directory: " + root.u8string());
    for (const auto& part : relative) { path /= part; if (fs::is_symlink(fs::symlink_status(path))) throw std::runtime_error("Symlink output: " + path.u8string()); }
}
Json outputs(const fs::path& root) {
    Json result = Json::object();
    for (const auto& entry : fs::recursive_directory_iterator(root)) if (entry.is_regular_file()) {
        if (entry.is_symlink()) throw std::runtime_error("Symlink generated output: " + entry.path().u8string());
        result[entry.path().lexically_relative(root).generic_u8string()] = fingerprint(entry.path());
    }
    return result;
}
bool reusable(const Json& state, const Json& options, const fs::path& target, const std::set<fs::path>& excluded) {
    if (!state.is_object() || state.value("formatVersion", 0) != 1 || state.value("options", Json()) != options ||
        !state.contains("inputs") || !state["inputs"].is_object() || !state.contains("outputs") || !state["outputs"].is_object()) return false;
    for (auto it = state["inputs"].begin(); it != state["inputs"].end(); ++it) if (fingerprint(fs::u8path(it.key()), excluded) != it.value()) return false;
    for (auto it = state["outputs"].begin(); it != state["outputs"].end(); ++it) {
        auto relative = fs::u8path(it.key()); safeDestination(target, relative);
        if (fingerprint(target / relative) != it.value()) return false;
    }
    return true;
}
void publish(const fs::path& stage, const fs::path& target, const Json& fresh, const Json& previous, const fs::path& backup) {
    std::set<fs::path> touched; std::vector<fs::path> changed;
    std::vector<fs::path> replacedDirectories, removedDirectories;
    for (auto it = fresh.begin(); it != fresh.end(); ++it) touched.insert(fs::u8path(it.key()));
    if (previous.is_object()) for (auto it = previous.begin(); it != previous.end(); ++it) touched.insert(fs::u8path(it.key()));
    for (const auto& path : touched) {
        safeDestination(target, path);
        if (fs::is_directory(target / path)) {
            if (fresh.contains(path.generic_u8string())) {
                // A directory may become a file only when every descendant file
                // is an unchanged stale output owned by this mod.
                for (const auto& entry : fs::recursive_directory_iterator(target / path)) {
                    auto relative = entry.path().lexically_relative(target); auto key = relative.generic_u8string();
                    safeDestination(target, relative);
                    if (entry.is_regular_file() && (!previous.contains(key) || fresh.contains(key) || fingerprint(entry.path()) != previous[key]))
                        throw std::runtime_error("Directory contains unowned or edited files: " + (target / path).u8string());
                }
                replacedDirectories.push_back(target / path);
            }
        } else if (fs::exists(target / path)) {
            if (!fs::is_regular_file(target / path)) throw std::runtime_error("Output is not a regular file: " + (target / path).u8string());
            writeFile(backup / path, readFile(target / path));
        }
    }
    try {
        for (const auto& path : touched) if (!fresh.contains(path.generic_u8string()) && fs::is_regular_file(target / path)) {
            auto key = path.generic_u8string();
            if (fingerprint(target / path) == previous[key]) { changed.push_back(path); fs::remove(target / path); }
        }
        for (const auto& directory : replacedDirectories) {
            std::vector<fs::path> directories{directory};
            for (const auto& entry : fs::recursive_directory_iterator(directory)) if (entry.is_directory()) directories.push_back(entry.path());
            std::sort(directories.rbegin(), directories.rend());
            for (const auto& path : directories) {
                if (!fs::is_empty(path)) throw std::runtime_error("Directory changed during publication: " + path.u8string());
                fs::remove(path); removedDirectories.push_back(path);
            }
        }
        for (auto it = fresh.begin(); it != fresh.end(); ++it) {
            auto path = fs::u8path(it.key()); changed.push_back(path);
            writeFile(target / path, readFile(stage / path));
        }
    } catch (...) {
        for (auto it = changed.rbegin(); it != changed.rend(); ++it) {
            std::error_code ignored;
            try { if (fs::exists(backup / *it)) writeFile(target / *it, readFile(backup / *it)); else fs::remove(target / *it, ignored); } catch (...) {}
        }
        for (auto it = removedDirectories.rbegin(); it != removedDirectories.rend(); ++it) { std::error_code ignored; fs::create_directories(*it, ignored); }
        throw;
    }
}
void commitCache(const fs::path& cache) {
    // Cache-only housekeeping cannot turn a completed publication into failure.
    try {
#ifdef _WIN32
        fs::remove(cache / "state.json");
#endif
        fs::rename(cache / "state.json.tmp", cache / "state.json");
    } catch (const std::exception& error) { std::cerr << "Warning: build succeeded but cache could not be saved: " << error.what() << '\n'; }
}
void refreshCachedAssets(Json state, const fs::path& target, const fs::path& cache) {
    checkCancelled();
    const auto files = state.value("refreshableAssets", Json::array());
    if (!files.is_array()) throw std::runtime_error("Invalid cached asset paths");
    auto stage = cache / ("refresh-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    try {
        Json updated = Json::object();
        for (const auto& value : files) {
            checkCancelled();
            auto relative = fs::u8path(value.get<std::string>()); auto key = relative.generic_u8string();
            safeDestination(target, relative);
            if (!state["outputs"].contains(key)) throw std::runtime_error("Unowned cached asset path");
            auto content = readFile(target / relative);
            const std::string marker = "\r<!-- force cache refresh: ";
            auto offset = content.rfind(marker);
            if (offset == std::string::npos || content.size() < 5 || content.substr(content.size() - 5) != " -->\r")
                throw std::runtime_error("Missing cached asset refresh comment");
            content.resize(offset);
            content += marker + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + " -->\r";
            writeFile(stage / "output" / relative, content);
            updated[key] = fingerprint(stage / "output" / relative);
            state["outputs"][key] = updated[key];
        }
        writeFile(cache / "state.json.tmp", state.dump(2));
        checkCancelled();
        // Publication and cache commit form a non-cancellable section.
        publish(stage / "output", target, updated, Json::object(), stage / "backup");
        commitCache(cache);
        std::error_code ignored; fs::remove_all(stage, ignored);
    } catch (...) { std::error_code ignored; fs::remove_all(stage, ignored); fs::remove(cache / "state.json.tmp", ignored); throw; }
}
}
void build(const Request& request) {
    CancellationScope cancellation(request.cancelFile);
    checkCancelled();
    // Build output is consumed live by editor and pipeline process streams.
    std::cout << std::unitbuf;
    if (request.inputs.empty()) throw std::runtime_error("Specify a mod folder, modinfo.json/jsonc or a quoted glob");
    std::set<fs::path> inputs, explicitInputs, targets;
    for (const auto& input : request.inputs) {
        checkCancelled();
        fs::path path = fs::u8path(input);
        if (fs::exists(path)) {
            auto metadata = normalizedPath(metadataPath(path));
            inputs.insert(metadata); explicitInputs.insert(metadata); continue;
        }
        auto wildcard = input.find_first_of("*?{[!(");
        if (wildcard == std::string::npos) throw std::runtime_error("Build input does not exist: " + input);
        auto slash = input.find_last_of("/\\", wildcard);
        fs::path root = slash == std::string::npos ? fs::current_path() : fs::absolute(fs::u8path(input.substr(0, slash + 1)));
        auto pattern = slash == std::string::npos ? input : input.substr(slash + 1);
        matchesGlob("", pattern); // Validate syntax even when the root folder is absent.
        if (fs::is_directory(root)) for (const auto& match : selectFiles(root, pattern)) {
            const auto metadata = metadataPath(root / match);
            inputs.insert(normalizedPath(metadataPath(metadata.parent_path())));
        }
    }
    // Globs select package roots. An explicitly named child can still be built alone.
    const auto discovered = inputs;
    for (const auto& input : discovered) {
        if (explicitInputs.contains(input)) continue;
        for (const auto& parent : discovered)
            if (input.parent_path() != parent.parent_path() && contained(input.parent_path(), parent.parent_path())) {
                inputs.erase(input); break;
            }
    }
    if (inputs.empty() && !request.allowEmpty) throw std::runtime_error("No mods matched the build inputs");
    if (request.listInputs) {
        Json paths = Json::array();
        for (const auto& input : inputs) paths.push_back(input.u8string());
        std::cout << paths.dump() << '\n';
        return;
    }
    if (inputs.empty()) {
        std::cout << "No mods matched the build inputs; skipping\n";
        return;
    }
    std::vector<std::pair<Mod, fs::path>> mods;
    auto outputRoot = normalizedPath(request.output);
    for (const auto& input : inputs) {
        auto mod = readMod(input);
        Json development = mod.json.value("Development", Json::object());
        auto configured = text(development, "DeployPath", text(mod.json, "out", "${annoMods}/${modName}"));
        configured = replace(replace(configured, "${annoMods}", outputRoot.u8string()), "${modName}", mod.name);
        if (configured.find("${") != std::string::npos) throw std::runtime_error("Unknown deployment variable: " + configured);
        auto path = fs::u8path(configured); auto target = normalizedPath(path.is_absolute() ? path : mod.root / path);
        for (const auto& component : target.relative_path()) safeName(component.u8string());
        if (contained(mod.root, target)) throw std::runtime_error("Build destination must not contain the source mod");
        for (const auto& existing : targets) if (contained(target, existing) || contained(existing, target)) throw std::runtime_error("Overlapping build destinations: " + target.u8string());
        targets.insert(target); mods.emplace_back(std::move(mod), target);
    }
    for (const auto& owner : mods) for (const auto& other : mods) {
        if (&owner != &other && (contained(owner.second, other.first.root) || contained(other.first.root, owner.second)))
            throw std::runtime_error("Build destination overlaps another source mod: " + owner.second.u8string());
    }
    std::vector<fs::path> archives;
    std::vector<Json> completedOutputs;
    if (!request.packageTemplate.empty()) {
        std::set<std::string> names;
        for (const auto& item : mods) {
            auto filename = zipFilename(item.first, request.packageTemplate);
            if (!names.insert(asciiLower(filename)).second) throw std::runtime_error("ZIP filename collision: " + filename);
            auto archive = outputRoot / fs::u8path(filename);
            if (fs::is_symlink(fs::symlink_status(archive)) || fs::is_directory(archive))
                throw std::runtime_error("ZIP destination must be a regular file: " + archive.u8string());
            for (const auto& other : mods) if (contained(archive, other.first.root) || contained(archive, other.second) || contained(other.second, archive))
                throw std::runtime_error("ZIP destination overlaps a source or built mod: " + archive.u8string());
            archives.push_back(archive);
        }
        assertDistinctZipNames(outputRoot, archives);
        for (const auto& item : mods) validateReadme(item.first);
    }
    for (const auto& item : mods) {
        checkCancelled();
        const auto& mod = item.first; const auto& target = item.second;
        std::cout << "Build " << mod.metadata.u8string() << "\nTarget folder: " << target.u8string() << '\n';
        if (fs::is_symlink(fs::symlink_status(mod.root / ".modcache"))) throw std::runtime_error("Symlink .modcache is unsupported");
        auto key = fingerprintText(target.u8string()); std::replace(key.begin(), key.end(), ':', '-');
        auto cache = mod.root / ".modcache" / "native-v1" / key;
        fs::create_directories(cache);
        auto optionPath = [](const fs::path& path) { return path.empty() ? std::string() : normalizedPath(path).u8string(); };
        Json options = {{"output", target.u8string()}, {"annomod", executablePath().u8string()}, {"annoRda", optionPath(request.annoRda)}, {"rdm4", optionPath(request.rdm4)}, {"annotex", optionPath(request.annotex)}, {"refreshAssets", request.refreshAssets}};
        std::set<fs::path> excluded{outputRoot, target};
        // Do not exclude an ancestor of the source when the selected mods folder is shared.
        for (auto it = excluded.begin(); it != excluded.end();) if (contained(mod.root, *it)) it = excluded.erase(it); else ++it;
        Json previous = Json::object();
        try { if (fs::exists(cache / "state.json")) previous = readJson(cache / "state.json"); } catch (const std::exception&) {}
        if (!previous.is_object()) previous = Json::object();
        if (previous.contains("outputs") && !previous["outputs"].is_object()) previous = Json::object();
        bool reuse = false;
        try { reuse = !request.force && reusable(previous, options, target, excluded); }
        catch (const std::exception&) { /* A missing or unreadable cached input triggers a fresh build. */ }
        if (reuse) {
            validateOutput(request, target, previous["outputs"]);
            checkCancelled();
            if (request.refreshAssets) {
                refreshCachedAssets(previous, target, cache);
                std::cout << mod.name << ": conversion cache reused; refreshed deployment assets\n";
            } else std::cout << mod.name << ": no update required\n";
            completedOutputs.push_back(previous["outputs"]);
            continue;
        }
        checkCancelled();
        static std::atomic<unsigned long> serial{0};
        auto temporary = cache / ("stage-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(serial++));
        try {
            fs::create_directories(temporary / "output");
            Session session{request, {}, {}, excluded, {}, {}, {}};
            session.inputs.insert(executablePath());
            auto rda = request.annoRda.empty() ? mod.root / ".vanilla" : normalizedPath(request.annoRda);
            buildMod(session, mod, temporary / "output", rda);
            checkCancelled();
            for (const auto& input : session.inputs) if (fs::is_directory(input) && input != mod.root &&
                (contained(target, input) || contained(input, target)))
                throw std::runtime_error("Build destination overlaps a bundled source mod: " + target.u8string());
            auto generated = outputs(temporary / "output");
            validateOutput(request, temporary / "output", generated);
            Json captures = previous.value("vanilla", Json::object());
            if (!captures.is_object()) captures = Json::object();
            Json freshCaptures = Json::object();
            // Prepare snapshots and the cache state before changing installed files.
            for (const auto& entry : session.vanilla) {
                for (const auto& root : session.snapshotRoots) if (contained(entry.second, root)) safeDestination(root, entry.second.lexically_relative(root));
                writeFile(entry.second, readFile(entry.first));
                freshCaptures[entry.second.u8string()] = fingerprint(entry.second);
            }
            std::vector<std::string> retired;
            for (auto it = captures.begin(); it != captures.end(); ++it) {
                auto path = fs::u8path(it.key());
                for (const auto& root : session.snapshotRoots) if (contained(path, root)) {
                    safeDestination(root, path.lexically_relative(root));
                    if (!freshCaptures.contains(it.key()) && fs::is_regular_file(path) && fingerprint(path) == it.value()) fs::remove(path);
                    retired.push_back(it.key()); break;
                }
            }
            for (const auto& key : retired) captures.erase(key);
            for (auto it = freshCaptures.begin(); it != freshCaptures.end(); ++it) captures[it.key()] = it.value();
            Json state = {{"formatVersion", 1}, {"options", options}, {"inputs", Json::object()}, {"outputs", generated}, {"vanilla", captures}};
            state["refreshableAssets"] = Json::array();
            for (const auto& path : session.refreshableAssets) state["refreshableAssets"].push_back(path.lexically_relative(temporary / "output").generic_u8string());
            for (const auto& input : session.inputs) state["inputs"][input.u8string()] = fingerprint(input, excluded);
            writeFile(cache / "state.json.tmp", state.dump(2));
            checkCancelled();
            // A cancellation arriving after this point must wait for the whole
            // deployment and its cache state, rather than interrupting writes.
            publish(temporary / "output", target, generated, previous.value("outputs", Json::object()), temporary / "backup");
            commitCache(cache);
            completedOutputs.push_back(std::move(generated));
            std::error_code ignored; fs::remove_all(temporary, ignored); std::cout << mod.name << " done\n";
        } catch (...) { std::error_code ignored; fs::remove_all(temporary, ignored); fs::remove(cache / "state.json.tmp", ignored); throw; }
    }
    for (size_t i = 0; i < archives.size(); ++i) {
        checkCancelled();
        std::vector<fs::path> files;
        for (auto it = completedOutputs[i].begin(); it != completedOutputs[i].end(); ++it) files.push_back(fs::u8path(it.key()));
        std::cout << "Package " << archives[i].u8string() << '\n';
        writeZip(mods[i].second, files, mods[i].second.filename().u8string(), archives[i]);
    }
}
}
