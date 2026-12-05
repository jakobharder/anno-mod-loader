#include "check.h"
#include <algorithm>

namespace annocheck {
void checkXml(Module& mod, const fs::path& file, pugi::xml_document& doc,
              const std::string& text, Report& report) {
    const auto& definitions = rules()[mod.game == "1800" ? "modops7" : "modops8"];
    const auto root = doc.document_element();
    const auto isPatch = std::string_view(root.name()) == "ModOps";
    const auto visit = [&](const auto& self, pugi::xml_node node, bool operation) -> void {
        const auto name = std::string{node.name()};
        const auto line = lineAt(text, node.offset_debug());
        auto add = [&](const std::string& code, const std::string& level, const std::string& message) {
            report.add(code, level, file, line, message);
        };
        if (node.type() == pugi::node_comment) {
            if (std::string{node.value()}.find("--") != std::string::npos)
                add("xml-comment", "warning", "Nested comments and -- inside XML comments are invalid.");
            return;
        }
        if (node.type() != pugi::node_element) return;
        if (operation && name != "ModOps") {
            if (!definitions.contains(name)) add("modop-element", "warning", "Expected ModOp, Group, Include or supported Asset shorthand.");
            else {
                if (name == "ModOp") {
                    bool type = !!node.attribute("Type");
                    if (mod.game != "1800") for (const auto* key : {"Merge", "Replace", "Add", "Remove", "Append", "Prepend"}) type |= !!node.attribute(key);
                    if (!type) add("modop-type", "warning", "Missing Type or supported shorthand attribute.");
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
