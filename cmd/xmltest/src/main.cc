#include "xml_operations.h"
#include "xml_auto_serializer.h"

#include "pugixml.hpp"
#include "spdlog/spdlog.h"

#include "anno_xml.h"
#include "parse_args.h"
#include "version.h"
#include "game_data.h"
#include "mod_defaults.h"

#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

using namespace xmlops;

bool path_equal(const std::filesystem::path& a, const std::filesystem::path& b) {
#ifndef _WIN32
    auto stricmp = [](auto a, auto b) { return strcasecmp(a, b); };
#endif
    return stricmp(a.string().c_str(), b.string().c_str()) == 0;
}

void apply_patch(std::shared_ptr<pugi::xml_document> doc, const fs::path& modPath, const fs::path& patchPath,
    const ModEnvironment& environment)
{
    XmlPatchType patch_type = XmlPatchType::Assets;
    fs::path mainPatchFile = patchPath;
    if (patchPath.parent_path().filename() == "infotips") {
        mainPatchFile = "data/infotips/export.bin.xml";
        patch_type = XmlPatchType::InfoTips;
    }
    else if (patchPath.filename() != "export.bin.xml"
        && patchPath.stem().extension() != ".fc"
        && patchPath.stem().extension() != ".cfg") {
        if (patchPath.filename().string().find("template") == std::string::npos) {
            mainPatchFile = "data/base/config/export/assets.xml";
        }
        else {
            mainPatchFile = "data/base/config/export/templates.xml";
        }
    }
    else if (patchPath.filename() == "export.bin.xml") {
        patch_type = XmlPatchType::InfoTips;
    }
    const fs::path fullPath = modPath / mainPatchFile;
    if (!fs::exists(fullPath)) {
        return;
    }
    spdlog::info("Prepatch: {}", fullPath.string());

    const auto mod_id = environment.ModID(modPath);

    auto operations = XmlOperation::GetXmlOperationsFromFile(fullPath,
        mod_id,
        mod_id,
        &environment.variables,
        mainPatchFile,
        fs::absolute(modPath));
    for (auto& operation : operations) {
        operation.Apply(doc, patch_type);
    }
}

int command_show(const XmltestParameters& params, std::ostream& out) {
    auto target_doc = XmlAutoSerializer::read(params.targetPath);
    std::string xpath;
    if (XmlAutoSerializer::getFormat(params.targetPath) == XmlAutoSerializerFormat::FormatInfoTips) {
        xpath = "//InfoTipData[Guid='" + params.patchPath.string() + "']";
    }
    else {
        xpath = "//Asset[Values/Standard/GUID='" + params.patchPath.string() + "']";
    }

    const auto nodes = target_doc->select_nodes(xpath.c_str());
    for (pugi::xpath_node node : nodes) {
        node.node().print(out, "\t");
        out << std::endl;
    }

    return 0;
}

std::shared_ptr<pugi::xml_document> _get_prepatched(const XmltestParameters& params,
    const ModEnvironment& environment, bool hide = false) {
    // disable debug as we don't want that for prepatch files
    spdlog::set_level(hide ? spdlog::level::critical : spdlog::level::info);
    auto doc = xmlops::XmlAutoSerializer::read(params.targetPath);
    if (!doc) {
        return {};
    }

    auto patch_game_path = fs::relative(params.patchPath, params.modPaths.front());
    for (auto dep : params.prepatchPaths) {
        apply_patch(doc, dep, patch_game_path, environment);
    }
    spdlog::set_level(params.verbose ? spdlog::level::debug : spdlog::level::info);
    return doc;
}

std::shared_ptr<pugi::xml_document> _patch(std::shared_ptr<pugi::xml_document> doc,
    const XmltestParameters& params, const std::string& patch_content, const ModEnvironment& environment) {

    const auto mod_path = fs::absolute(params.modPaths.front());
    const auto game_path = fs::absolute(params.patchPath).lexically_relative(mod_path);
    spdlog::debug("Game Path: {}", game_path.string());
    const auto mod_name = "xmltest";
    const auto mod_id = environment.ModID(mod_path);
    const auto& variables = environment.variables;

    auto loader = [&mod_path, &mod_id, &variables, &mod_name, &patch_content, &game_path, &params](const fs::path& file_path) {
        std::vector<char> buffer;
        size_t size;
        spdlog::debug("Include: {}", file_path.string());

        // handle additional paths
        fs::path search_path = mod_path;
        for (auto& path : params.modPaths) {
            if (fs::exists(path / file_path)) {
                search_path = path;
                break;
            }
        }

        if (params.useStdin && path_equal(file_path, params.stdinPath)) {
            return std::make_shared<XmlOperationContext>(patch_content.data(), patch_content.size(), file_path, mod_id, &variables, mod_name);
        }

        // read found (or just mod_path)
        if (!XmlOperationContext::ReadFile(search_path / file_path, buffer, size)) {
            spdlog::error("{}: Failed to open {}", mod_name, file_path.string());
            return std::shared_ptr<XmlOperationContext>{};
        }
        return std::make_shared<XmlOperationContext>(buffer.data(), size, file_path, mod_id, &variables, mod_name);
    };
    auto context = (params.useStdin && path_equal(game_path, params.stdinPath)) ?
        std::make_shared<XmlOperationContext>(patch_content.data(), patch_content.size(), game_path, mod_id, &variables, mod_name, loader) :
        std::make_shared<XmlOperationContext>(game_path, mod_path, mod_id, &variables, mod_name);
    context->SetLoader(loader);

    XmlPatchType patch_type = XmlPatchType::Assets;
    if (XmlAutoSerializer::getFormat(params.targetPath) == XmlAutoSerializerFormat::FormatInfoTips) {
        patch_type = XmlPatchType::InfoTips;
    }

    auto start = std::chrono::high_resolution_clock::now();
    auto operations = XmlOperation::GetXmlOperations(context, game_path);
    for (auto& operation : operations) {
        operation.Apply(doc, patch_type);
    }

    XmlAutoSerializer::fix(doc.get(), params.patchPath.stem());

    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    spdlog::debug("Time: {}ms {} ({}:{})", duration, "Group", context->GetGenericPath(), 0);
    std::cout << fmt::format("ModOp time: {:.3f}s", duration / 1000.0f) << std::endl;
    return doc;
}

int command_diff(const XmltestParameters& params, const std::string& patch_content, std::ostream& out) {
    spdlog::debug("Target: {}", params.targetPath.string());
    spdlog::debug("Patch: {}", params.patchPath.string());
    for (auto& path : params.modPaths) {
        spdlog::debug("Mod path: {}", path.string());
    }

    const auto environment = ReadModDefaults(params.modPaths.front(), params.prepatchPaths);
    auto doc = _get_prepatched(params, environment);
    if (!doc) {
        out << "Could not find patch target" << std::endl;
        return 0;
    }

    doc = _patch(doc, params, patch_content, environment);
    auto prepatched_doc = _get_prepatched(params, environment, true);

    const auto inner_extension = params.patchPath.stem().extension();
    if (inner_extension == L".cfg" || inner_extension == L".fc") {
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

        out << "##annodiff##";
        out << open_mode << std::endl << original.diff(patched) << close_mode << std::endl;

        out << "##annodiff##";
        out << open_mode << std::endl << original.get_touched() << close_mode << std::endl;
    }

    return 0;
}

int command_patch(const XmltestParameters& params, const std::string& patch_content) {
    spdlog::debug("Target: {}", params.targetPath.string());
    spdlog::debug("Patch: {}", params.patchPath.string());
    for (auto& path : params.modPaths) {
        spdlog::debug("Mod path: {}", path.string());
    }

    const auto environment = ReadModDefaults(params.modPaths.front(), params.prepatchPaths);
    auto doc = _get_prepatched(params, environment);
    doc = _patch(doc, params, patch_content, environment);

    if (!params.skipOutput) {
        if (!XmlAutoSerializer::write(doc.get(), params.outputFile, true)) {
            printf("Could not open file for writing\n");
        }
    }

    return 0;
}

int main(int argc, const char **argv)
{
    if (argc == 2 && std::strcmp(argv[1], "--capabilities") == 0) {
        std::cout << "{\"gameDataVersion\":2,\"commands\":[\"list\",\"read\",\"extract\",\"index\"]}\n";
        return 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "--version") == 0) {
        std::printf("%s: Anno %s, loader %s\n", kToolName, kGameName, kLoaderVersion);
        return 0;
    }

    const int dataResult = gameDataCommand(argc, argv);
    if (dataResult >= 0) return dataResult;

    XmltestParameters params;
    if (!parseArguments(argc, argv, params)) {
        return -1;
    }

    std::string patch_content;
    if (params.useStdin) {
        for (std::string line; std::getline(std::cin, line); ) {
            patch_content += line + "\n";
        }
    }

    spdlog::set_level(params.verbose ? spdlog::level::debug : spdlog::level::info);

    try {
        if (params.command == XmltestParameters::Command::Show) {
            return command_show(params, std::cout);
        }
        else if (params.command == XmltestParameters::Command::Diff) {
            return command_diff(params, patch_content, std::cout);
        }
        else {
            return command_patch(params, patch_content);
        }
    }
    catch (const std::exception& error) {
        spdlog::error("{}", error.what());
        return 1;
    }

    return 0;
}
