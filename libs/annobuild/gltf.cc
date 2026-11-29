#include "build.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <set>
#include <stdexcept>

namespace annobuild {
namespace {
bool endsWith(const std::string& value, const std::string& suffix) {
    return value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

fs::path relativePath(const std::string& value, const std::string& field) {
    auto path = fs::u8path(value).lexically_normal();
    if (path.is_absolute() || path.has_root_name()) throw std::runtime_error(field + " must be relative");
    for (const auto& part : path)
        if (part == "..") throw std::runtime_error(field + " must not escape the output directory");
    return path;
}

std::string unescapeUri(const std::string& uri) {
    std::string result;
    for (size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] != '%') { result += uri[i]; continue; }
        if (i + 2 >= uri.size() || !std::isxdigit(static_cast<unsigned char>(uri[i + 1])) ||
                !std::isxdigit(static_cast<unsigned char>(uri[i + 2])))
            throw std::runtime_error("Invalid percent escape in glTF buffer URI: " + uri);
        const auto byte = static_cast<char>(std::stoi(uri.substr(i + 1, 2), nullptr, 16));
        if (!byte) throw std::runtime_error("NUL in glTF buffer URI");
        result += byte;
        i += 2;
    }
    return result;
}

void prepareResources(Context& context, Json& document, const fs::path& source) {
    // rdm4 accepts textual glTF. Embed buffers so its staging location does not
    // change relative resource resolution; model conversion does not use images.
    for (auto& buffer : document.at("buffers")) {
        const auto uri = buffer.at("uri").get<std::string>();
        if (uri.rfind("data:", 0) == 0) continue;
        if (uri.find("://") != std::string::npos)
            throw std::runtime_error("Only local glTF buffer files are supported: " + uri);
        auto path = fs::u8path(unescapeUri(uri));
        if (!path.is_absolute()) path = source.parent_path() / path;
        path = fs::absolute(path).lexically_normal();
        context.depend(path);
        buffer["uri"] = "data:application/octet-stream;base64," + base64(readFile(path));
    }
    if (document.contains("images")) {
        // Same 1x1 PNG as vscode-anno/images/fake.png, without an installed asset.
        const std::string png = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAAAXNSR0IArs4c6QAAAARnQU1BAACxjwv8YQUAAAAJcEhZcwAADsMAAA7DAcdvqGQAAAANSURBVBhXY/j///9/AAn7A/0FQ0XKAAAAAElFTkSuQmCC";
        for (auto& image : document["images"]) {
            image.erase("bufferView");
            image.erase("mimeType");
            image["uri"] = png;
        }
    }
}

std::vector<size_t> matchingMeshes(Json& document, const std::function<bool(const std::string&)>& match) {
    std::vector<size_t> result;
    auto add = [&](size_t index) {
        if (index >= document.at("meshes").size()) throw std::runtime_error("Invalid glTF mesh index");
        if (std::find(result.begin(), result.end(), index) == result.end()) result.push_back(index);
    };
    for (size_t i = 0; i < document.at("meshes").size(); ++i)
        if (match(document["meshes"][i].value("name", ""))) add(i);
    for (auto& node : document.at("nodes")) {
        if (node.contains("mesh") && match(node.value("name", ""))) {
            const auto index = node["mesh"].get<size_t>();
            add(index);
            document["meshes"][index]["name"] = node["name"];
        }
    }
    return result;
}

struct Animation {
    std::string name;
    size_t index;
    std::vector<std::pair<size_t, std::string>> children;
};

std::vector<Animation> animations(Context& context, const Json& document) {
    std::vector<Animation> result;
    if (!document.contains("animations")) return result;
    const auto& nodes = document.at("nodes");
    for (size_t index = 0; index < document["animations"].size(); ++index) {
        const auto& animation = document["animations"][index];
        if (!animation.contains("channels") || animation["channels"].empty() ||
                !animation["channels"][0].contains("target") || !animation["channels"][0]["target"].contains("node")) {
            context.log("Warning: animation has no target node");
            continue;
        }
        const auto target = animation["channels"][0]["target"]["node"].get<size_t>();
        size_t parent = nodes.size();
        for (size_t n = 0; n < nodes.size(); ++n) {
            if (!nodes[n].contains("children")) continue;
            for (const auto& child : nodes[n]["children"])
                if (child.get<size_t>() == target) { parent = n; break; }
            if (parent != nodes.size()) break;
        }
        if (parent == nodes.size()) {
            context.log("Warning: animation target is not part of an armature group");
            continue;
        }
        Animation entry{nodes[parent].value("name", std::to_string(parent)), index, {}};
        auto path = relativePath(entry.name, "Animation name");
        if (path.empty() || path == "." || path.filename() != path)
            throw std::runtime_error("Animation name must be a filename: " + entry.name);
        std::vector<size_t> pending = nodes[parent]["children"].get<std::vector<size_t>>();
        std::set<size_t> visited;
        for (size_t n = 0; n < pending.size(); ++n) {
            const auto child = pending[n];
            if (child >= nodes.size() || !visited.insert(child).second)
                throw std::runtime_error("Invalid or cyclic glTF armature hierarchy");
            entry.children.emplace_back(child, nodes[child].value("name", ""));
            if (nodes[child].contains("children"))
                for (const auto& descendant : nodes[child]["children"]) pending.push_back(descendant.get<size_t>());
        }
        result.push_back(std::move(entry));
    }
    return result;
}

void selectAnimation(Json& document, const std::vector<Animation>& all, size_t selected) {
    if (all.empty()) return;
    for (const auto& animation : all)
        for (const auto& child : animation.children)
            document["nodes"][child.first]["name"] = animation.name == all[selected].name ? child.second :
                animation.name + "_" + child.second + "_" + animation.name;
    // Select the requested animation, including when multiple armatures exist.
    const auto keep = document["animations"][all[selected].index];
    document["animations"] = Json::array({keep});
}

struct TemporaryDirectory {
    fs::path path;
    explicit TemporaryDirectory(fs::path value) : path(std::move(value)) {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TemporaryDirectory() { std::error_code ignored; fs::remove_all(path, ignored); }
};

void exportModel(Context& context, const fs::path& tool, const Json& document,
                 const fs::path& input, const fs::path& output, size_t mesh,
                 const std::string& format, bool skeleton, bool animation) {
    writeFile(input, document.dump());
    fs::create_directories(output.parent_path());
    std::vector<std::string> arguments{"--gltf-mesh-index", std::to_string(mesh), "-g", format,
        "-o", output.u8string(), "-i", input.u8string(), "--force"};
    if (skeleton) arguments.push_back("--skeleton");
    if (animation) arguments.push_back("--animation");
    runProcess(tool, arguments);
    if (!fs::is_regular_file(output) || fs::file_size(output) == 0)
        throw std::runtime_error("rdm4 did not produce " + output.u8string());
}
}

void convertGltf(Context& context, const std::vector<fs::path>& files, const Json& options) {
    if (files.empty()) return;
    const auto tool = context.tool("rdm4");
    const auto changePath = relativePath(options.value("changePath", ""), "changePath");
    const auto animPath = relativePath(options.value("animPath", ""), "animPath");
    const auto plantPattern = options.value("plantPattern", "");
    const auto lodCount = options.value("lods", 4);
    const auto lods = std::max(1, std::min(9, lodCount));
    const auto normal = "P4h_N4b_G4b_B4b_T2h";
    const auto skeleton = "P4h_N4b_G4b_B4b_T2h_I4b";
    const auto plant = "P4h_N4b_G4b_B4b_T2h_C4b_C4b";
    std::regex plantRegex;
    if (!plantPattern.empty()) plantRegex = std::regex(plantPattern);
    for (const auto& file : files) {
        context.log("  => " + file.generic_u8string());
        const auto source = context.source / file;
        context.depend(source);
        auto original = readJson(source);
        if (!original.contains("meshes") || !original["meshes"].is_array() || original["meshes"].empty())
            throw std::runtime_error("glTF has no meshes: " + file.u8string());
        prepareResources(context, original, source);
        auto variantDocument = original;
        std::vector<std::string> variants;
        if (lodCount != 0)
            for (auto mesh : matchingMeshes(variantDocument, [](const auto& name) { return endsWith(name, "_lod0"); })) {
                const auto name = variantDocument["meshes"][mesh].at("name").get<std::string>();
                variants.push_back(name.substr(0, name.size() - 5));
            }
        const auto allAnimations = animations(context, original);
        const auto base = file.stem().u8string();
        TemporaryDirectory temporary(context.cache / "gltf-work" / file);
        const bool isPlant = !plantPattern.empty() && std::regex_search(file.generic_u8string(), plantRegex);
        for (size_t variantIndex = 0; variantIndex < std::max(size_t(1), variants.size()); ++variantIndex) {
            const auto variant = variants.size() > 1 ? variants[variantIndex] : std::string();
            for (int lod = 0; lod < lods; ++lod) {
                auto document = original;
                size_t mesh = 0;
                if (document["meshes"].size() > 1) {
                    if (!variants.empty()) {
                        auto candidates = matchingMeshes(document, [&](const auto& name) {
                            const auto ending = "_lod" + std::to_string(lod);
                            return variant.empty() ? endsWith(name, ending) : name == variant + ending;
                        });
                        if (candidates.empty()) {
                            context.log("     LOD " + std::to_string(lod) + ": skipped (no matching mesh)");
                            continue;
                        }
                        mesh = candidates.front();
                    } else if (lod > 0) continue;
                } else if (lod > 0) continue;
                const auto name = base + (variant.empty() ? "" : variant) +
                    (lodCount == 0 ? "" : "_lod" + std::to_string(lod));
                if (name.find_first_of("/\\") != std::string::npos)
                    throw std::runtime_error("Model variant name must not contain path separators: " + name);
                const auto target = context.output / file.parent_path() / changePath / fs::u8path(name + ".rdm");
                if (lod == 0 && !allAnimations.empty() && variant.empty()) {
                    for (size_t i = 0; i < allAnimations.size(); ++i) {
                        auto animated = document;
                        selectAnimation(animated, allAnimations, i);
                        const auto generated = temporary.path / ("animation-" + std::to_string(i) + ".rdm");
                        exportModel(context, tool, animated, temporary.path / "input.gltf", generated, mesh, skeleton, true, true);
                        const auto animation = generated.parent_path() / (generated.stem().u8string() + "_anim_0.rdm");
                        if (!fs::is_regular_file(animation) || fs::file_size(animation) == 0)
                            throw std::runtime_error("rdm4 did not produce animation " + allAnimations[i].name);
                        const auto animTarget = context.output / file.parent_path() / animPath /
                            fs::u8path(allAnimations[i].name + ".rdm");
                        fs::create_directories(animTarget.parent_path());
                        fs::copy_file(animation, animTarget, fs::copy_options::overwrite_existing);
                        context.log("  <= animation: " + fs::relative(animTarget, context.output).generic_u8string());
                        if (i == 0) {
                            fs::create_directories(target.parent_path());
                            fs::copy_file(generated, target, fs::copy_options::overwrite_existing);
                        }
                    }
                } else {
                    selectAnimation(document, allAnimations, 0);
                    const auto format = isPlant ? plant : allAnimations.empty() ? normal : skeleton;
                    exportModel(context, tool, document, temporary.path / "input.gltf", target, mesh, format,
                                !allAnimations.empty(), lod == 0 && !allAnimations.empty());
                }
                context.log("  <= " + fs::relative(target, context.output).generic_u8string());
            }
        }
    }
}
}
