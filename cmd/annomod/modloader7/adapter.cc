#include "xml_operations.h"
#include "xmlops_version.h"
#include "xml_auto_serializer.h"

#include "pugixml.hpp"
#include "spdlog/spdlog.h"

#include "anno_xml.h"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <vector>

#include "modloader/engine.h"
#include "cmd/annomod/adapter_io.h"

namespace modloader7_detail {
using namespace xmlops7;
using Parameters = modloader::Request;

bool path_equal(const std::filesystem::path& a, const std::filesystem::path& b) {
#ifndef _WIN32
    auto stricmp = [](auto a, auto b) { return strcasecmp(a, b); };
#endif
    return stricmp(a.u8string().c_str(), b.u8string().c_str()) == 0;
}

std::set<std::string> ReadActiveModIds(const Parameters& params)
{
    std::set<std::string> result;
    const auto add = [&result, &params](const fs::path& root) {
        auto filename = root / "modinfo.jsonc";
        if (!fs::exists(filename)) {
            filename = root / "modinfo.json";
        }
        if (!fs::exists(filename)) {
            return;
        }
        try {
            std::ifstream input(filename);
            if (!input) {
                throw std::runtime_error("cannot read modinfo");
            }
            const auto info = params.readModInfo ? nlohmann::json::parse(params.readModInfo(root))
                                                : nlohmann::json::parse(input, nullptr, true, true);
            if (!info.is_object() || !info.contains("ModID")) {
                return;
            }
            if (!info.at("ModID").is_string() || info.at("ModID").get<std::string>().empty()) {
                throw std::runtime_error("ModID must be a non-empty string");
            }
            result.insert(info.at("ModID").get<std::string>());
        }
        catch (const std::exception& error) {
            throw std::runtime_error(filename.string() + ": " + error.what());
        }
    };
    for (const auto& root : params.prepatchPaths) {
        add(root);
    }
    for (const auto& root : params.modPaths) {
        add(root);
    }
    return result;
}

void apply_patch(std::shared_ptr<pugi::xml_document> doc, const fs::path& modPath,
    const fs::path& patchPath, const std::set<std::string>& mod_ids, XmlOperationIndex* index)
{
    fs::path mainPatchFile = patchPath;
    if (patchPath.filename() != "export.bin.xml"
        && patchPath.stem().extension() != ".fc"
        && patchPath.stem().extension() != ".cfg"
        && (patchPath.filename().u8string().find("template") != std::string::npos
            || patchPath.filename().u8string().rfind("assets", 0) == 0
            || patchPath.stem().extension() == ".include"
            || std::string(doc->document_element().name()) == "AssetList"
            || std::string(doc->document_element().name()) == "Assets"
            || std::string(doc->document_element().name()) == "Templates")) {
        if (patchPath.filename().u8string().find("template") == std::string::npos) {
            mainPatchFile = "data/config/export/main/asset/assets.xml";
        }
        else {
            mainPatchFile = "data/config/export/main/asset/templates.xml";
        }
    }
    const fs::path fullPath = modPath / mainPatchFile;
    if (!fs::exists(fullPath)) {
        return;
    }
    spdlog::info("Prepatch: {}", fullPath.u8string());

    auto operations = XmlOperation::GetXmlOperationsFromFile(fullPath,
        modPath.filename().u8string(),
        mainPatchFile,
        fs::absolute(modPath));
    for (auto& operation : operations) {
        operation.Apply(doc, mod_ids, index);
    }
}

int command_show(const Parameters& params, std::ostream& out) {
    auto target_doc = modloader_tools::readTarget<XmlAutoSerializer>(params);
    const auto xpath = "//Asset[Values/Standard/GUID='" + params.patchPath.u8string() + "']";
    if (!target_doc) throw std::runtime_error("Could not read patch target");
    const auto nodes = target_doc->select_nodes(xpath.c_str());
    for (pugi::xpath_node node : nodes) {
        node.node().print(out, "\t");
        out << std::endl;
    }

    return 0;
}

std::shared_ptr<pugi::xml_document> _get_prepatched(
    const Parameters& params, const std::set<std::string>& mod_ids) {
    // Dependency preparation logs at info; the main patch uses the requested verbosity.
    spdlog::set_level(spdlog::level::info);
    auto doc = modloader_tools::readTarget<XmlAutoSerializer>(params);
    if (!doc) throw std::runtime_error("Could not read patch target");
    XmlOperationIndex index;
    auto patch_game_path = fs::relative(params.patchPath, params.modPaths.front());
    for (auto dep : params.prepatchPaths) {
        apply_patch(doc, dep, patch_game_path, mod_ids, &index);
    }
    spdlog::set_level(params.verbose ? spdlog::level::debug : spdlog::level::info);
    return doc;
}

std::shared_ptr<pugi::xml_document> _patch(std::shared_ptr<pugi::xml_document> doc,
    const Parameters& params, const std::string& patch_content,
    const std::set<std::string>& mod_ids) {

    const auto mod_path = fs::absolute(params.modPaths.front());
    const auto game_path = fs::absolute(params.patchPath).lexically_relative(mod_path);
    if (!(params.useStdin && path_equal(game_path, params.stdinPath))) {
        std::ifstream input(params.patchPath, std::ios::binary);
        if (!input) throw std::runtime_error("Cannot read patch " + params.patchPath.u8string());
    }
    spdlog::debug("Game Path: {}", game_path.u8string());
    const auto mod_name = "annomod";

    auto loader = [&mod_path, &mod_name, &patch_content, &params](const fs::path& file_path) {
        std::vector<char> buffer;
        size_t size;
        spdlog::debug("Include: {}", file_path.u8string());

        // handle additional paths
        fs::path search_path = mod_path;
        for (auto& path : params.modPaths) {
            if (fs::exists(path / file_path)) {
                search_path = path;
                break;
            }
        }

        if (params.useStdin && path_equal(file_path, params.stdinPath)) {
            return std::make_shared<XmlOperationContext>(patch_content.data(), patch_content.size(), file_path, mod_name);
        }

        // read found (or just mod_path)
        if (!XmlOperationContext::ReadFile(search_path / file_path, buffer, size)) {
            spdlog::error("{}: Failed to open {}", mod_name, file_path.u8string());
            return std::make_shared<XmlOperationContext>();
        }
        return std::make_shared<XmlOperationContext>(buffer.data(), size, file_path, mod_name);
    };
    auto context = (params.useStdin && path_equal(game_path, params.stdinPath)) ?
        std::make_shared<XmlOperationContext>(patch_content.data(), patch_content.size(), game_path, mod_name, loader) :
        std::make_shared<XmlOperationContext>(game_path, mod_path, mod_name);
    context->SetLoader(loader);

    auto start = std::chrono::high_resolution_clock::now();
    auto operations = XmlOperation::GetXmlOperations(context, game_path);
    for (auto& operation : operations) {
        operation.Apply(doc, mod_ids);
    }

    XmlAutoSerializer::fix(doc.get(), params.patchPath.stem());

    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    spdlog::debug("Time: {}ms {} ({}:{})", duration, "Group", context->GetGenericPath(), 0);
    std::cout << fmt::format("ModOp time: {:.3f}s", duration / 1000.0f) << std::endl;
    return doc;
}

int command_diff(const Parameters& params, const std::string& patch_content, std::ostream& out) {
    spdlog::debug("Target: {}", params.targetPath.u8string());
    spdlog::debug("Patch: {}", params.patchPath.u8string());
    for (auto& path : params.modPaths) {
        spdlog::debug("Mod path: {}", path.u8string());
    }

    const auto mod_ids = ReadActiveModIds(params);
    auto doc = _get_prepatched(params, mod_ids);
    auto prepatched_doc = std::make_shared<pugi::xml_document>();
    prepatched_doc->reset(*doc);
    doc = _patch(doc, params, patch_content, mod_ids);

    const auto inner_extension = params.patchPath.stem().extension();
    const std::string root = prepatched_doc->document_element().name();
    if (inner_extension == L".cfg" || inner_extension == L".fc"
        || (root != "AssetList" && root != "Assets" && root != "Texts" && root != "TextExport"
            && root != "Templates" && params.targetPath.filename() != "export.bin")) {
        const std::string open_mode = "<Config>";
        const std::string close_mode = "</Config>";

        out << "##annodiff##";
        doc->print(out, "  ");

        out << "##annodiff##";
        prepatched_doc->print(out, "  ");
    }
    else {
        AnnoXml original(*prepatched_doc);
        AnnoXml patched(*doc);

        const std::string open_mode = "<" + patched.get_mode() + "s>";
        const std::string close_mode = "</" + patched.get_mode() + "s>";

        auto changed = original.diff(patched);
        auto touched = original.get_touched();
        if (changed.empty() && touched.empty()) {
            changed = touched = "  <!-- No changes with the current options. -->\n";
        }

        out << "##annodiff##";
        out << open_mode << std::endl << changed << close_mode << std::endl;

        out << "##annodiff##";
        out << open_mode << std::endl << touched << close_mode << std::endl;
    }

    return 0;
}

int command_patch(const Parameters& params, const std::string& patch_content, std::ostream& out) {
    spdlog::debug("Target: {}", params.targetPath.u8string());
    spdlog::debug("Patch: {}", params.patchPath.u8string());
    for (auto& path : params.modPaths) {
        spdlog::debug("Mod path: {}", path.u8string());
    }

    const auto mod_ids = ReadActiveModIds(params);
    auto doc = _get_prepatched(params, mod_ids);
    doc = _patch(doc, params, patch_content, mod_ids);

    if (!params.skipOutput) {
        XmlAutoSerializer::write(doc.get(), out, params.outputFile, true);
    }

    return 0;
}

int execute(const Parameters& params, const std::string& patch_content, std::ostream& out) {
    modloader_tools::DiagnosticScope diagnostics(params);
    spdlog::set_level(params.verbose ? spdlog::level::debug : spdlog::level::info);
    try {
        int result;
        if (params.command == modloader::Action::Show) result = command_show(params, out);
        else if (params.command == modloader::Action::Diff) result = command_diff(params, patch_content, out);
        else result = command_patch(params, patch_content, out);
        return result;
    } catch (const std::exception& error) {
        spdlog::error("{}", error.what());
        return 1;
    }
}
}
const modloader::Engine& modloader::modloader7() {
    static const Engine engine{"1800", xmlops7::kLoaderVersion, modloader_tools::parserVersion<PUGIXML_VERSION>(), modloader7_detail::execute};
    return engine;
}
