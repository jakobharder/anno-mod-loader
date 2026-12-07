#include "check.h"
#include <algorithm>

namespace annocheck {
void checkCreatorName(const Module& mod, const std::map<fs::path, std::string>& xml, Report& report) {
    if (!mod.valid) return;
    // Legacy shared content intentionally has no single CreatorName.
    if (mod.id == "shared-pools-and-definitions") return;
    if (mod.info.contains("CreatorName") && mod.info["CreatorName"].is_string() &&
        !creatorKey(mod.info["CreatorName"]).empty()) return;
    std::string details;
    for (const auto& [file, text] : xml) {
        pugi::xml_document doc;
        if (!doc.load_buffer(text.data(), text.size(), pugi::parse_default | pugi::parse_fragment)) continue;
        for (auto asset : doc.select_nodes("//Asset[Values/Standard/GUID][Template or BaseAssetGUID]")) {
            if (!details.empty()) details += "\n";
            details += file.generic_u8string() + ":" + std::to_string(report.lineAt(file, text, asset.node().offset_debug()));
        }
    }
    if (!details.empty()) report.add("creator-missing", "error", mod.metadata, report.metadataLine(mod.metadata, "$/CreatorName"),
        "Set CreatorName in modinfo when adding assets.",
        "Asset declarations with GUID and Template or BaseAssetGUID require CreatorName:\n" + details);
}
void checkXml(Module& mod, const fs::path& file, pugi::xml_document& doc,
              const std::string& text, Report& report) {
    const auto& definitions = rules()[mod.game == "1800" ? "modops7" : "modops8"];
    const auto root = doc.document_element();
    const auto isPatch = std::string_view(root.name()) == "ModOps";
    const auto visit = [&](const auto& self, pugi::xml_node node, bool operation) -> void {
        const auto name = std::string{node.name()};
        auto add = [&](const std::string& code, const std::string& level, const std::string& message) {
            report.add(code, level, file, report.lineAt(file, text, node.offset_debug()), message);
        };
        if (node.type() == pugi::node_comment) {
            if (std::string{node.value()}.find("--") != std::string::npos)
                add("xml-comment", "warning", "Nested comments and -- inside XML comments are invalid.");
            return;
        }
        if (node.type() != pugi::node_element) return;
        if (operation && name != "ModOps") {
            if (!definitions.contains(name) && !(mod.game != "1800" && name == "Assets")) add("modop-element", "warning", "Unsupported patch element " + Json(name).dump() + "; expected ModOp, Group, Include or supported Asset shorthand.");
            else {
                if (name == "ModOp") {
                    bool type = !!node.attribute("Type");
                    if (mod.game != "1800") for (const auto* key : {"Merge", "Replace", "Add", "Remove", "Append", "Prepend"}) type |= !!node.attribute(key);
                    if (!type) add("modop-type", "warning", "ModOp requires Type or a supported shorthand attribute.");
                }
                if (name == "Include") {
                    auto include = std::string{node.attribute("File").as_string()};
                    std::replace(include.begin(), include.end(), '\\', '/');
                    if (include.empty()) add("include-file", "warning", "Include requires File.");
                    else {
                        const auto target = fs::weakly_canonical(include.front() == '/' ? mod.root / include.substr(1) : file.parent_path() / fs::u8path(include));
                        const auto child = target.lexically_relative(mod.root);
                        if (child.empty() || *child.begin() == "..") add("include-path", "warning", "Include must stay inside its mod root.");
                        else if (!fs::is_regular_file(target)) add("include-file", "warning", "Include file not found: " + include);
                    }
                }
            }
        }
        for (auto child : node.children()) self(self, child, operation && (name == "ModOps" || name == "Group"));
    };
    // XML comments are retained so the parser's permissive comment handling is checked explicitly.
    for (auto node : doc.children()) visit(visit, node, isPatch);
}
}
