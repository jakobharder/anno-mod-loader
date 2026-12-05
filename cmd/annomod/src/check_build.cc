#include "check.h"
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace annocheck {
namespace {
std::map<fs::path, std::string> declarations(const Module& mod, const std::map<fs::path, Module>& modules,
                                            const std::set<fs::path>& owned, Report& report) {
    std::map<fs::path, std::string> xml;
    std::set<fs::path> visited;
    const auto load = [&](const auto& self, const fs::path& file) -> void {
        if (!visited.insert(file).second) return;
        const auto relative = file.lexically_relative(mod.root);
        if (relative.empty() || *relative.begin() == ".." || !owned.contains(file) || !fs::is_regular_file(file)) {
            report.complete = false;
            report.add("declarations-skipped", "info", file, 1, "Asset declarations in this include could not be inspected.");
            return;
        }
        auto text = annobuild::readFile(file);
        pugi::xml_document doc;
        const auto parsed = doc.load_buffer(text.data(), text.size(), pugi::parse_default | pugi::parse_fragment);
        if (!parsed) {
            report.complete = false;
            report.add("declarations-skipped", "info", file, report.lineAt(file, text, parsed.offset), parsed.description());
            return;
        }
        xml.emplace(file, std::move(text));
        const auto includes = [&](const auto& visit, pugi::xml_node node) -> void {
            const std::string_view kind = node.name();
            if (kind == "Include") {
                auto name = std::string{node.attribute("File").as_string()};
                std::replace(name.begin(), name.end(), '\\', '/');
                if (!name.empty()) self(self, fs::weakly_canonical(name.front() == '/' ? mod.root / name.substr(1) : file.parent_path() / fs::u8path(name)));
            } else if (kind == "ModOps" || kind == "Group")
                for (auto child : node.children()) visit(visit, child);
        };
        for (auto node : doc.children()) includes(includes, node);
    };
    for (const auto& file : owned) {
        if (lower(file.extension().u8string()) != ".xml") continue;
        auto owner = file.parent_path();
        while (!modules.contains(owner) && owner != owner.parent_path()) owner = owner.parent_path();
        if (owner == mod.root) load(load, file);
    }
    return xml;
}
}
annobuild::OutputValidator buildValidator(bool guidRanges) {
    return [guidRanges, registries = std::map<std::string, Json>{}](const fs::path& output, const std::vector<fs::path>& generated) mutable {
        const auto root = fs::weakly_canonical(output);
        Report report;
        std::map<fs::path, Module> modules;
        std::set<fs::path> owned;
        for (const auto& relative : generated) {
            if (relative.is_absolute() || std::find(relative.begin(), relative.end(), fs::path("..")) != relative.end())
                throw std::runtime_error("Unsafe generated build path: " + relative.u8string());
            auto file = fs::weakly_canonical(root / relative);
            auto local = file.lexically_relative(root);
            if (local.empty() || *local.begin() == ".." || !fs::is_regular_file(file))
                throw std::runtime_error("Cannot inspect generated build output: " + file.u8string());
            owned.insert(file);
            if (file.filename() == "modinfo.json" || file.filename() == "modinfo.jsonc") {
                auto [entry, added] = modules.try_emplace(file.parent_path(), Module{file.parent_path(), file});
                if (!added && file.filename() == "modinfo.jsonc") entry->second.metadata = file;
            }
        }
        if (!modules.contains(root)) report.add("metadata-missing", "error", root / "modinfo.json", 1, "Build output requires modinfo.json or modinfo.jsonc.");
        for (auto& [path, mod] : modules) {
            Report metadata;
            checkMetadata(mod, metadata);
            reportMetadata(mod, metadata, report);
            const auto xml = declarations(mod, modules, owned, report);
            checkCreatorName(mod, xml, report);
            checkPersonalGuids(xml, report);
            if (mod.valid && mod.info.contains("GuidRanges") && !mod.info["GuidRanges"].empty()) {
                if (!registries.contains(mod.game)) {
                    if (mod.game != "1800" && mod.game != "117")
                        throw std::runtime_error("No GUID registry is available for Anno " + mod.game + ".");
                    if (!guidRanges) registries[mod.game] = bundledGuidRegistry(mod.game);
                    else {
                        std::cout << "Download GUID ranges for Anno " << mod.game << '\n';
                        try { registries[mod.game] = downloadGuidRegistry(mod.game); }
                        catch (const std::exception& error) { throw std::runtime_error("GUID registry download failed for Anno " + mod.game + ": " + error.what()); }
                    }
                }
                checkGuidRangeDeclarations(mod, registries.at(mod.game), report);
            }
        }
        bool failed = false;
        for (const auto& diagnostic : report.diagnostics) {
            failed |= diagnostic["severity"] == "error";
            std::cerr << diagnostic["file"].get<std::string>() << ':' << diagnostic["line"] << ": [" << diagnostic["severity"].get<std::string>() << "] " << diagnostic["code"].get<std::string>() << ": " << diagnostic["message"].get<std::string>() << '\n';
            if (diagnostic.contains("details")) std::cerr << diagnostic["details"].get<std::string>() << '\n';
        }
        if (failed) throw std::runtime_error("Build quality checks failed.");
    };
}
}
