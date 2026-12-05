#include "modloader/engine.h"
#include "loader2070/loader.h"
#include "xmlops_version.h"
#include "libs/xmlops8/src/xml_logging.h"
#include "pugixml.hpp"
#include <nlohmann/json.hpp>

#include <iostream>
#include <chrono>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using loader2070::Bytes;

Bytes readTarget(const modloader::Request& request) {
    return request.readTarget ? request.readTarget() : loader2070::readFile(request.targetPath);
}

pugi::xml_document parse(const Bytes& bytes) {
    pugi::xml_document doc;
    const auto result = doc.load_buffer(bytes.data(), bytes.size());
    if (!result) throw std::runtime_error(std::string("Invalid XML target: ") + result.description());
    return doc;
}

std::map<std::string, std::string> assets(pugi::xml_node node) {
    std::map<std::string, std::string> result;
    const auto visit = [&](const auto& self, pugi::xml_node current) -> void {
        if (std::string_view(current.name()) == "Asset") {
            const auto guid = current.child("Values").child("Standard").child("GUID").child_value();
            if (*guid) { std::ostringstream stream; current.print(stream, "\t"); result[guid] = stream.str(); }
        }
        for (auto child : current.children()) self(self, child);
    };
    visit(visit, node);
    return result;
}

int execute(const modloader::Request& request, const std::string& stdinContent, std::ostream& out) {
    try {
        if (request.command != modloader::Action::Show && request.modPaths.size() != 1)
            throw std::runtime_error("Anno 2070 uses one --mod include root; use --prepatch for ordered prerequisite patches");
        auto original = readTarget(request);
        if (request.command == modloader::Action::Show) {
            auto doc = parse(original);
            const auto selected = doc.select_nodes(("//Asset[Values/Standard/GUID='" + request.patchPath.u8string() + "']").c_str());
            for (auto node : selected) { node.node().print(out, "\t"); out << '\n'; }
            return 0;
        }
        const auto root = fs::canonical(request.modPaths.front());
        const auto modId = [&](const fs::path& path) {
            return request.readModInfo ? nlohmann::json::parse(request.readModInfo(path)).value("ModID", std::string{}) : loader2070::readModId(path);
        };
        const auto relative = fs::weakly_canonical(request.patchPath).lexically_relative(root);
        loader2070::Variables variables;
        std::map<std::string, fs::path> identities;
        const auto activate = [&](const fs::path& mod) {
            if (!fs::is_directory(mod)) return;
            const auto canonical = fs::canonical(mod);
            const auto id = modId(canonical);
            if (id.empty()) return;
            const auto [existing, inserted] = identities.emplace(id, canonical);
            if (!inserted && existing->second != canonical)
                throw std::runtime_error("duplicate ModID: " + id);
            variables[id] = "true";
        };
        for (const auto& mod : request.prepatchPaths) activate(mod);
        for (const auto& mod : request.modPaths) activate(mod);
        const auto log = [&request](xmlops8::LogLevel level, const xmlops8::LogContext& context, std::string_view message) {
            if (request.diagnostic) {
                if (level == xmlops8::LogLevel::Warning || level == xmlops8::LogLevel::Error)
                    request.diagnostic(level == xmlops8::LogLevel::Error, std::string{message});
            } else std::cerr << xmlops8::logging::FormatLine(static_cast<xmlops8::logging::Level>(level), context, message);
        };
        auto prepatched = std::move(original);
        for (const auto& mod : request.prepatchPaths) {
            auto dependencyPath = relative;
            if (request.patchPath.stem().extension() == ".include") dependencyPath = "data/config/game/assets.xml";
            if (!fs::exists(mod / dependencyPath)) continue;
            std::cerr << "Prepatch " << modId(mod) << ": " << dependencyPath.u8string() << '\n';
            prepatched = loader2070::applyXml(std::move(prepatched), mod, dependencyPath, variables, {}, log, {}, false, false,
                request.readModInfo ? std::optional<std::string>{modId(mod)} : std::nullopt);
        }
        loader2070::Overrides overrides;
        if (request.useStdin) overrides[loader2070::normalizeGamePath(request.stdinPath.lexically_normal())] = Bytes(stdinContent.begin(), stdinContent.end());
        const auto started = std::chrono::steady_clock::now();
        auto patched = loader2070::applyXml(prepatched, root, relative, variables, {}, log, overrides, request.verbose, false,
            request.readModInfo ? std::optional<std::string>{modId(root)} : std::nullopt);
        if (request.verbose) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
            const auto message = "Time: " + std::to_string(elapsed) + "ms Group (" + relative.generic_u8string() + ":0)";
            log(xmlops8::LogLevel::Debug, {xmlops8::LogType::General, modId(root)}, message);
        }
        if (request.command == modloader::Action::Patch) {
            if (!request.skipOutput) out.write(patched.data(), static_cast<std::streamsize>(patched.size()));
            return 0;
        }
        auto before = parse(prepatched), after = parse(patched);
        const auto oldAssets = assets(before), newAssets = assets(after);
        if (std::string_view(before.document_element().name()) != "AssetList" &&
            std::string_view(before.document_element().name()) != "Assets") {
            out << "##annodiff##"; after.print(out, "  ");
            out << "##annodiff##"; before.print(out, "  ");
        } else {
            std::ostringstream changed, touched;
            for (const auto& [guid, text] : oldAssets) {
                const auto found = newAssets.find(guid);
                if (found == newAssets.end() || found->second != text) {
                    touched << text;
                    if (found != newAssets.end()) changed << found->second;
                }
            }
            for (const auto& [guid, text] : newAssets) if (!oldAssets.count(guid)) changed << text;
            auto changedText = changed.str();
            auto touchedText = touched.str();
            if (changedText.empty() && touchedText.empty()) {
                changedText = touchedText = "  <!-- No changes with the current options. -->\n";
            }
            out << "##annodiff##<Assets>\n" << changedText << "</Assets>\n";
            out << "##annodiff##<Assets>\n" << touchedText << "</Assets>\n";
        }
        return 0;
    } catch (const std::exception& error) {
        if (request.diagnostic) request.diagnostic(true, error.what());
        else std::cerr << "annomod 2070: " << error.what() << '\n';
        return 1;
    }
}
} // namespace

const modloader::Engine& modloader::modloader2070() {
    static const std::string parser = std::to_string(PUGIXML_VERSION / 1000) + "." + std::to_string(PUGIXML_VERSION / 10 % 100);
    static const Engine engine{"2070", xmlops8::kLoaderVersion, parser.c_str(), execute};
    return engine;
}
