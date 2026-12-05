#include "mod_folder_check.h"
#include "xml_operations.h"
#include "xmlops_version.h"
#include "xml_auto_serializer.h"
#include "libs/xmlops8/src/xml_logging.h"

#include "pugixml.hpp"
#include "spdlog/spdlog.h"

#include "anno_xml.h"
#include "mod_defaults.h"

#include <stdexcept>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

#include "modloader/engine.h"
#include "cmd/annomod/adapter_io.h"

namespace modloader8_detail {
using namespace xmlops8;
using Parameters = modloader::Request;

// annomod's own messages go through spdlog, the library has its own logger (same line format, stdout).
// Keep both at the same verbosity.
void set_log_level(bool verbose) {
    spdlog::set_level(verbose ? spdlog::level::debug : spdlog::level::info);
    logging::SetLevel(verbose ? logging::Level::Debug : logging::Level::Info);
}

bool path_equal(const std::filesystem::path& a, const std::filesystem::path& b) {
#ifndef _WIN32
    auto stricmp = [](auto a, auto b) { return strcasecmp(a, b); };
#endif
    return stricmp(a.u8string().c_str(), b.u8string().c_str()) == 0;
}

void apply_patch(std::shared_ptr<pugi::xml_document> doc, const fs::path& modPath, const fs::path& patchPath,
    const ModEnvironment& environment, XmlOperationIndex* index)
{
    XmlPatchType patch_type = XmlPatchType::Assets;
    fs::path mainPatchFile = patchPath;
    if (patchPath.parent_path().filename() == "infotips") {
        mainPatchFile = "data/infotips/export.bin.xml";
        patch_type = XmlPatchType::InfoTips;
    }
    else if (patchPath.filename() != "export.bin.xml"
        && patchPath.stem().extension() != ".fc"
        && patchPath.stem().extension() != ".cfg"
        && (patchPath.filename().u8string().find("template") != std::string::npos
            || patchPath.filename().u8string().rfind("assets", 0) == 0
            || patchPath.stem().extension() == ".include"
            || std::string(doc->document_element().name()) == "AssetList"
            || std::string(doc->document_element().name()) == "Assets"
            || std::string(doc->document_element().name()) == "Templates")) {
        if (patchPath.filename().u8string().find("template") == std::string::npos) {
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
    spdlog::info("Prepatch: {}", fullPath.u8string());

    const auto mod_id = environment.ModID(modPath);
    const auto absolute_mod_path = fs::absolute(modPath);

    auto context = std::make_shared<XmlOperationContext>(mainPatchFile,
        absolute_mod_path, mod_id, &environment.variables);
    auto operations = XmlOperation::GetXmlOperations(context, mainPatchFile);
    for (auto& operation : operations) {
        operation.Apply(doc, patch_type, true, index);
    }
    context->LogSlowOperationSummary();
}

int command_show(const Parameters& params, std::ostream& out) {
    auto target_doc = modloader_tools::readTarget<XmlAutoSerializer>(params);
    std::string xpath;
    if (XmlAutoSerializer::getFormat(params.targetPath) == XmlAutoSerializerFormat::FormatInfoTips) {
        xpath = "//InfoTipData[Guid='" + params.patchPath.u8string() + "']";
    }
    else {
        xpath = "//Asset[Values/Standard/GUID='" + params.patchPath.u8string() + "']";
    }

    if (!target_doc) throw std::runtime_error("Could not read patch target");
    const auto nodes = target_doc->select_nodes(xpath.c_str());
    for (pugi::xpath_node node : nodes) {
        node.node().print(out, "\t");
        out << std::endl;
    }

    return 0;
}

std::shared_ptr<pugi::xml_document> _get_prepatched(const Parameters& params,
    const ModEnvironment& environment, XmlOperationIndex* index) {
    // Dependency preparation logs at info; the main patch uses the requested verbosity.
    set_log_level(false);
    auto doc = modloader_tools::readTarget<XmlAutoSerializer>(params);
    if (!doc) throw std::runtime_error("Could not read patch target");
    auto patch_game_path = fs::relative(params.patchPath, params.modPaths.front());
    for (auto dep : params.prepatchPaths) {
        apply_patch(doc, dep, patch_game_path, environment, index);
    }
    set_log_level(params.verbose);
    return doc;
}

std::shared_ptr<pugi::xml_document> _patch(std::shared_ptr<pugi::xml_document> doc,
    const Parameters& params, const std::string& patch_content, const ModEnvironment& environment,
    XmlOperationIndex* index) {

    const auto mod_path = fs::absolute(params.modPaths.front());
    const auto game_path = fs::absolute(params.patchPath).lexically_relative(mod_path);
    if (!(params.useStdin && path_equal(game_path, params.stdinPath))) {
        std::ifstream input(params.patchPath, std::ios::binary);
        if (!input) throw std::runtime_error("Cannot read patch " + params.patchPath.u8string());
    }
    spdlog::debug("Game Path: {}", game_path.u8string());
    const auto mod_id = environment.ModID(mod_path);
    const auto& variables = environment.variables;

    auto loader = [&mod_path, &mod_id, &variables, &patch_content, &params](const fs::path& file_path) {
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
            return std::make_shared<XmlOperationContext>(patch_content.data(), patch_content.size(), file_path, mod_id, &variables);
        }

        // read found (or just mod_path)
        if (!XmlOperationContext::ReadFile(search_path / file_path, buffer, size)) {
            LogError(LogContext{LogType::FileOpen, mod_id}, "Failed to open {}", file_path.u8string());
            return std::shared_ptr<XmlOperationContext>{};
        }
        return std::make_shared<XmlOperationContext>(buffer.data(), size, file_path, mod_id, &variables);
    };
    auto context = (params.useStdin && path_equal(game_path, params.stdinPath)) ?
        std::make_shared<XmlOperationContext>(patch_content.data(), patch_content.size(), game_path, mod_id, &variables, loader) :
        std::make_shared<XmlOperationContext>(game_path, mod_path, mod_id, &variables);
    context->SetLoader(loader);

    XmlPatchType patch_type = XmlPatchType::Assets;
    if (XmlAutoSerializer::getFormat(params.targetPath) == XmlAutoSerializerFormat::FormatInfoTips) {
        patch_type = XmlPatchType::InfoTips;
    }

    auto start = std::chrono::high_resolution_clock::now();
    auto operations = XmlOperation::GetXmlOperations(context, game_path);
    for (auto& operation : operations) {
        operation.Apply(doc, patch_type, true, index);
    }
    context->LogSlowOperationSummary();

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

    const auto environment = ReadModDefaults(params.modPaths.front(), params.prepatchPaths, params.readModInfo);
    CheckModFolderNames(params.modPaths.front(), environment.ModID(params.modPaths.front()));
    XmlOperationIndex index;
    auto doc = _get_prepatched(params, environment, &index);
    auto prepatched_doc = std::make_shared<pugi::xml_document>();
    prepatched_doc->reset(*doc);
    doc = _patch(doc, params, patch_content, environment, &index);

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

    const auto environment = ReadModDefaults(params.modPaths.front(), params.prepatchPaths, params.readModInfo);
    CheckModFolderNames(params.modPaths.front(), environment.ModID(params.modPaths.front()));
    XmlOperationIndex index;
    auto doc = _get_prepatched(params, environment, &index);
    doc = _patch(doc, params, patch_content, environment, &index);

    if (!params.skipOutput) {
        XmlAutoSerializer::write(doc.get(), out, params.outputFile, true);
    }

    return 0;
}

int execute(const Parameters& params, const std::string& patch_content, std::ostream& out) {
    modloader_tools::DiagnosticScope diagnostics(params);
    struct XmlDiagnostics {
        bool active;
        explicit XmlDiagnostics(const Parameters& request) : active(!!request.diagnostic) {
            if (active) {
                logging::SetSink([](std::string_view) {});
                SetLogCallback([&request](LogLevel level, const LogContext& context, std::string_view message) {
                    if (request.contentDiagnosticsOnly && context.type != LogType::General &&
                        context.type != LogType::FileOpen && context.type != LogType::XmlParse &&
                        context.type != LogType::ModOpSyntax && context.type != LogType::XPathError &&
                        context.type != LogType::NodeNotFound && context.type != LogType::ExcessiveTargets) return;
                    if (level == LogLevel::Warning || level == LogLevel::Error)
                        request.diagnostic(level == LogLevel::Error, std::string{message});
                });
            }
        }
        ~XmlDiagnostics() { if (active) logging::Reset(); }
    } xmlDiagnostics(params);
    set_log_level(params.verbose);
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
const modloader::Engine& modloader::modloader8() {
    static const Engine engine{"117", xmlops8::kLoaderVersion, modloader_tools::parserVersion<PUGIXML_VERSION>(), modloader8_detail::execute};
    return engine;
}
