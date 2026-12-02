#include "xml_operations.h"

#include "str_helper.h"
#include "xml_logging.h"
#include "xml_pugi_helper.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <unordered_set>

namespace xmlops8 {

namespace {

constexpr std::string_view kAssetGuidPredicatePrefix = "//Asset[Values/Standard/GUID=";

// True for "//Asset[Values/Standard/GUID='…']" and the double quoted variant.
bool IsSlowAssetGuidPath(std::string_view path)
{
    const auto begin = path.find(kAssetGuidPredicatePrefix);
    if (begin == std::string_view::npos) {
        return false;
    }
    const auto quote_pos = begin + kAssetGuidPredicatePrefix.size();
    if (quote_pos >= path.size() || (path[quote_pos] != '\'' && path[quote_pos] != '"')) {
        return false;
    }
    const char closing[] = {path[quote_pos], ']'};
    return path.find(std::string_view{closing, sizeof(closing)}, quote_pos + 1) != std::string_view::npos;
}

struct AssetValuesGuidPath
{
    std::string_view guid;   // The digits between the quotes.
    size_t           length; // Length of the matched prefix, up to and including "/Values".
};

// Matches the long form of the "@<guid>" helper:
//   //Asset[Values/Standard/GUID='1234']/Values<tail>
//   //Asset[Values/Standard/GUID="1234"]/Values<tail>
// where <tail> is empty or starts with a single '/'. Anything else (a predicate on Values, a
// descendant step, the Asset node itself, a non numeric GUID, ...) is left to the generic XPath
// evaluation. A union in
// the tail keeps its meaning because the prefix is rewritten in place and Select does not
// use the index for paths containing '|'.
std::optional<AssetValuesGuidPath> MatchAssetValuesGuidPath(std::string_view path)
{
    constexpr std::string_view kValuesStep = "/Values";

    if (!path.starts_with(kAssetGuidPredicatePrefix)) {
        return std::nullopt;
    }
    auto pos = kAssetGuidPredicatePrefix.size();
    if (pos >= path.size()) {
        return std::nullopt;
    }
    const char quote = path[pos++];
    if (quote != '\'' && quote != '"') {
        return std::nullopt;
    }
    const auto digits_begin = pos;
    while (pos < path.size() && path[pos] >= '0' && path[pos] <= '9') {
        ++pos;
    }
    if (pos == digits_begin || pos + 1 >= path.size() || path[pos] != quote || path[pos + 1] != ']') {
        return std::nullopt;
    }
    const auto guid = path.substr(digits_begin, pos - digits_begin);
    pos += 2;

    if (!path.substr(pos).starts_with(kValuesStep)) {
        return std::nullopt;
    }
    pos += kValuesStep.size();
    if (pos < path.size() && (path[pos] != '/' || (pos + 1 < path.size() && path[pos + 1] == '/'))) {
        // Not a plain child step ("/Values[...]", "/ValuesX", "/Values//Foo"): leave it to XPath.
        return std::nullopt;
    }
    return AssetValuesGuidPath{guid, pos};
}

} // namespace

constexpr size_t kMaxModOpTargets = 5000;

XmlOperationContext::XmlOperationContext(const fs::path& mod_relative_path,
                                         const fs::path& mod_base_path,
                                         std::string_view mod_id,
                                         const std::map<std::string, std::string>* variables) : mod_id_(mod_id)
{
    mod_base_path_ = mod_base_path;
    variables_ = variables;

    include_loader_ = [this, &mod_base_path](const fs::path& file_path) {
        std::vector<char> buffer;
        size_t size;
        if (!ReadFile(mod_base_path / file_path, buffer, size)) {
            const auto file_path_str = file_path.string();
            logging::Error(LogContext{ LogType::FileOpen, this->mod_id_ }, "Failed to open {}", file_path_str);
            return std::shared_ptr<XmlOperationContext>{};
        }
        return std::make_shared<XmlOperationContext>(buffer.data(), size, file_path,
            this->mod_id_, this->variables_,
            *this->include_loader_);
    };

    const auto loaded = (*include_loader_)(mod_relative_path);
    if (loaded)
    {
        doc_ = loaded->doc_;
        offset_data_ = loaded->offset_data_;
        doc_path_ = loaded->doc_path_;
    }
}

XmlOperationContext::XmlOperationContext(const char* buffer, size_t size,
                                         const fs::path& doc_path,
                                         std::string_view mod_id,
                                         const std::map<std::string, std::string>* variables,
                                         std::optional<include_loader_t> include_loader) : mod_id_(mod_id)
{    variables_ = variables;

    include_loader_ = include_loader;
    doc_path_ = doc_path.generic_string();

    offset_data_ = BuildOffsetData(buffer, size);
    doc_ = std::make_shared<pugi::xml_document>();

    auto parse_result = doc_->load_buffer(buffer, size);
    if (!parse_result) {
        // pugixml can retain nodes parsed before the error.
        doc_.reset();
        const auto line = this->GetLine(parse_result.offset);
        const auto desc = parse_result.description();
        logging::Error(LogContext{ LogType::XmlParse, mod_id }, "Failed to parse: {} ({}:{})",
                       desc, doc_path_, line);
    }
}

std::shared_ptr<XmlOperationContext> XmlOperationContext::OpenInclude(const fs::path& file_path) const
{
    if (!include_loader_) {
        return {};
    }

    auto include = (*include_loader_)(file_path);
    if (include) {
        include->include_loader_ = this->include_loader_;
        include->slow_operations_ = this->slow_operations_;
    }
    return include;
}

size_t XmlOperationContext::GetLine(ptrdiff_t offset) const
{
    auto it = std::lower_bound(offset_data_.begin(), offset_data_.end(), offset);
    return (it - offset_data_.begin()) + 1;
}

pugi::xml_node XmlOperationContext::GetRoot() const
{
    if (!doc_) {
        return {};
    }

    const auto root = doc_->root();
    if (!root.first_child() || !pugih::equals(root.first_child(), "ModOps")) {
        Error(LogType::XmlParse, "Doesn't contain ModOps root node");
        return {};
    }

    return root.first_child();
}

template<typename... Args>
void XmlOperationContext::Debug(std::string_view msg, const Args &... args) const
{
    logging::LogRuntime(logging::Level::Debug, LogContext{ LogType::General, mod_id_ }, msg, args...);
}

void XmlOperationContext::Debug(std::string_view msg, pugi::xml_node node) const
{
    const auto line = node ? GetLine(node) : 0;
    logging::Debug(LogContext{ LogType::General, mod_id_ }, "{} ({}:{})", msg, doc_path_, line);
}

void XmlOperationContext::Warn(LogType type, std::string_view msg, pugi::xml_node node) const
{
    const auto line = node ? GetLine(node) : 0;
    logging::Warn(LogContext{ type, mod_id_ }, "{} ({}:{})", msg, doc_path_, line);
}

void XmlOperationContext::Error(LogType type, std::string_view msg, pugi::xml_node node) const
{
    const auto line = node ? GetLine(node) : 0;
    logging::Error(LogContext{ type, mod_id_ }, "{} ({}:{})", msg, doc_path_, line);
}

void XmlOperationContext::TrackSlowOperation(std::string_view pattern, std::string_view warning,
    pugi::xml_node node) const
{
    slow_operations_->count++;
    if (slow_operations_->warned_patterns.emplace(pattern).second) {
        Warn(LogType::Quality, warning, node);
    }
}

void XmlOperationContext::LogSlowOperationSummary() const
{
    if (slow_operations_->summary_logged) {
        return;
    }
    slow_operations_->summary_logged = true;
    if (slow_operations_->count > 50) {
        logging::Error(LogContext{ LogType::Quality, mod_id_ },
            "This mod harms your loading time with {} slow operations.", slow_operations_->count);
    }
    else if (slow_operations_->count > 10) {
        logging::Warn(LogContext{ LogType::Quality, mod_id_ },
            "This mod harms your loading time with {} slow operations.", slow_operations_->count);
    }
}

size_t XmlOperationContext::GetSlowOperationCount() const
{
    return slow_operations_->count;
}

bool XmlOperationContext::ReadFile(const fs::path& file_path, std::vector<char>& buffer, size_t& size)
{
    std::ifstream ifs(file_path, std::ios::in | std::ios::ate);
    if (!ifs) {
        return false;
    }

    size = ifs.tellg();
    ifs.seekg(0, std::ios::beg);
    buffer.resize(size);
    ifs.read(buffer.data(), size);
    return true;
}

XmlOperationContext::offset_data_t XmlOperationContext::BuildOffsetData(const char* buffer, size_t size)
{
    offset_data_t result;
    for (size_t i = 0; i < size; ++i) {
        if (buffer[i] == '\n') {
            result.push_back(i);
        }
    }
    return result;
}

namespace {

bool IsSimplePropertyName(std::string_view name)
{
    constexpr std::string_view first = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_:";
    constexpr std::string_view rest = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_:0123456789.-";
    return !name.empty() && first.find(name.front()) != std::string_view::npos &&
        name.find_first_not_of(rest) == std::string_view::npos;
}

std::optional<pugi::xml_node>& LastAssetSearch()
{
    static std::optional<pugi::xml_node> node;
    return node;
}

void CacheIndexedAsset(pugi::xml_node asset)
{
    size_t depth = 0;
    for (auto node = asset; node.parent(); node = node.parent()) {
        ++depth;
    }
    // FindAsset's default speculation level caches the third node below the document.
    if (depth < 3) {
        return;
    }
    while (depth > 3) {
        asset = asset.parent();
        --depth;
    }
    LastAssetSearch() = asset;
}

pugi::xml_node AssetAncestor(pugi::xml_node node)
{
    for (; node; node = node.parent()) {
        if (pugih::equals(node, "Asset")) {
            return node;
        }
    }
    return {};
}

std::string_view HelperGuid(pugi::xml_node asset)
{
    return pugih::child(pugih::child(pugih::child(asset, "Values"), "Standard"), "GUID").child_value();
}

bool MatchesRawGuid(pugi::xml_node asset, std::string_view guid)
{
    if (std::strcmp(asset.name(), "Asset") != 0) {
        return false;
    }
    for (auto values : asset.children("Values")) {
        for (auto standard : values.children("Standard")) {
            for (auto candidate : standard.children("GUID")) {
                if (candidate.child_value() == guid) {
                    return true;
                }
            }
        }
    }
    return false;
}

template<typename Map>
void EraseNode(Map& map, const std::string& key, pugi::xml_node node)
{
    const auto entry = map.find(key);
    if (entry == map.end()) {
        return;
    }
    auto& nodes = entry->second;
    nodes.erase(node.internal_object());
    if (nodes.empty()) {
        map.erase(entry);
    }
}

void SortDocumentOrder(std::vector<pugi::xml_node>& nodes)
{
    std::vector<pugi::xpath_node> xpath_nodes;
    xpath_nodes.reserve(nodes.size());
    for (const auto node : nodes) {
        xpath_nodes.emplace_back(node);
    }
    pugi::xpath_node_set ordered{xpath_nodes.data(), xpath_nodes.data() + xpath_nodes.size()};
    ordered.sort();
    nodes.clear();
    nodes.reserve(ordered.size());
    for (const auto node : ordered) {
        nodes.push_back(node.node());
    }
}

class IndexMutation
{
public:
    IndexMutation(XmlOperationIndex* index, std::shared_ptr<pugi::xml_document> doc,
        pugi::xml_node target, XmlOperation::Type type,
        const std::vector<pugi::xml_node>& content) : index_(index)
    {
        if (!index_) {
            return;
        }

        index_->BeginMutation(doc);
        const bool adds_values = std::any_of(content.begin(), content.end(), [](pugi::xml_node node) {
            return std::strcmp(node.name(), "Values") == 0;
        });
        // Cover the outer asset, including any nested assets and their properties.
        for (auto node = target; node; node = node.parent()) {
            if (pugih::equals(node, "Asset")) {
                root_ = node;
            }
        }
        if (root_ == target && adds_values && (type == XmlOperation::Type::Replace ||
            type == XmlOperation::Type::AddNextSibling || type == XmlOperation::Type::AddPrevSibling)) {
            root_ = target.parent();
        }
        if (!root_) {
            if (type == XmlOperation::Type::Merge) {
                root_ = target;
            }
            else if (type == XmlOperation::Type::Remove) {
                root_ = std::strcmp(target.name(), "Values") == 0 ? target.parent() : target;
            }
            else if (type == XmlOperation::Type::Replace) {
                root_ = target.parent() ? target.parent() : target;
            }
            else if (adds_values && (type == XmlOperation::Type::Add || type == XmlOperation::Type::Assets)) {
                // A new Values child also makes children of its siblings eligible properties.
                root_ = target;
            }
            else if (adds_values && (type == XmlOperation::Type::AddNextSibling ||
                                    type == XmlOperation::Type::AddPrevSibling)) {
                root_ = target.parent();
            }
        }
        restore_ = root_ != target || (type != XmlOperation::Type::Remove && type != XmlOperation::Type::Replace);

        if (root_) {
            index_->RemoveSubtree(root_);
        }
    }

    IndexMutation(const IndexMutation&) = delete;
    IndexMutation& operator=(const IndexMutation&) = delete;

    ~IndexMutation()
    {
        if (index_ && root_ && restore_) {
            index_->AddSubtree(root_);
        }
        if (index_) {
            index_->EndMutation();
        }
    }

private:
    XmlOperationIndex* index_ = nullptr;
    pugi::xml_node root_;
    bool restore_ = false;
};

} // namespace

void XmlOperationIndex::BeginMutation(std::shared_ptr<pugi::xml_document> doc)
{
    if (built_ && document_.lock() != doc) {
        built_ = false;
        guids_.clear();
        properties_.clear();
        values_containers_.clear();
        document_.reset();
    }
    ++mutation_depth_;
}

void XmlOperationIndex::Build(std::shared_ptr<pugi::xml_document> doc)
{
    guids_.clear();
    properties_.clear();
    values_containers_.clear();
    document_ = doc;
    built_ = true;
    AddSubtree(doc->root());
}

void XmlOperationIndex::AddAsset(pugi::xml_node asset)
{
    const auto helper_guid = HelperGuid(asset);
    if (!helper_guid.empty()) {
        guids_[std::string{helper_guid}][asset.internal_object()] = asset;
    }
    for (auto values : asset.children("Values")) {
        for (auto standard : values.children("Standard")) {
            for (auto guid : standard.children("GUID")) {
                guids_[guid.child_value()][asset.internal_object()] = asset;
            }
        }
    }
}

void XmlOperationIndex::RemoveAsset(pugi::xml_node asset)
{
    const auto helper_guid = HelperGuid(asset);
    if (!helper_guid.empty()) {
        EraseNode(guids_, std::string{helper_guid}, asset);
    }
    for (auto values : asset.children("Values")) {
        for (auto standard : values.children("Standard")) {
            for (auto guid : standard.children("GUID")) {
                EraseNode(guids_, guid.child_value(), asset);
            }
        }
    }
}

void XmlOperationIndex::AddSubtree(pugi::xml_node node)
{
    if (!built_ || !node) {
        return;
    }
    if (node.child("Values")) {
        values_containers_.insert(node.internal_object());
    }
    if (pugih::equals(node, "Asset")) {
        AddAsset(node);
    }
    // Match the generic Property selector: //Property[../../Values].
    if (node.type() == pugi::node_element && values_containers_.count(node.parent().parent().internal_object())) {
        properties_[node.name()][node.internal_object()] = node;
    }
    for (const auto& child : node.children()) {
        AddSubtree(child);
    }
}

void XmlOperationIndex::RemoveSubtree(pugi::xml_node node)
{
    if (!built_ || !node) {
        return;
    }
    if (pugih::equals(node, "Asset")) {
        RemoveAsset(node);
    }
    if (node.type() == pugi::node_element && values_containers_.count(node.parent().parent().internal_object())) {
        EraseNode(properties_, node.name(), node);
    }
    for (const auto& child : node.children()) {
        RemoveSubtree(child);
    }
    values_containers_.erase(node.internal_object());
}

std::vector<pugi::xml_node> XmlOperationIndex::FindGuid(std::shared_ptr<pugi::xml_document> doc,
    const std::string& guid, bool raw_xpath)
{
    if (!built_ || document_.lock() != doc) {
        Build(doc);
    }
    const auto entry = guids_.find(guid);
    std::vector<pugi::xml_node> result;
    if (entry != guids_.end()) {
        for (const auto& [_, node] : entry->second) {
            // Helper lookup stops at outer assets; raw XPath includes every matching Asset.
            if (raw_xpath ? MatchesRawGuid(node, guid) : (!AssetAncestor(node.parent()) && HelperGuid(node) == guid)) {
                result.push_back(node);
            }
        }
    }
    SortDocumentOrder(result);
    return result;
}

std::vector<pugi::xml_node> XmlOperationIndex::FindProperty(std::shared_ptr<pugi::xml_document> doc,
    const std::string& property)
{
    if (!built_ || document_.lock() != doc) {
        Build(doc);
    }
    const auto entry = properties_.find(property);
    std::vector<pugi::xml_node> result;
    if (entry != properties_.end()) {
        for (const auto& [_, node] : entry->second) result.push_back(node);
    }
    return result;
}

void XmlLookup::Result::free()
{
    if (temporary_ && wrapper_parent_) {
        wrapper_parent_.remove_child(*temporary_);
        temporary_ = {};
    }
}

XmlLookup::XmlLookup() { }

XmlLookup::XmlLookup(const std::string& path,
                     const std::string& guid,
                     const std::string& property,
                     const std::string& templ,
                     pugi::xpath_variable_set* variables,
                     std::shared_ptr<XmlOperationContext> context,
                     pugi::xml_node node,
                     const bool skip_values,
                     const XmlPatchType patch_type)
{
    context_ = context;
    node_ = node;
    variables_ = variables;

    empty_path_ = path.empty();
    negative_ = !path.empty() && path[0] == '!';

    std::string read_path = negative_ ? path.substr(1) : path;

    slow_asset_guid_path_ = IsSlowAssetGuidPath(read_path);

    if (!read_path.empty() && (read_path.front() == '$' || read_path.front() == '#')) {
        path_ = read_path.substr(0);
        ReplaceStaticVariables(path_);

        const auto var = read_path.substr(1);
        if (!variables_->get(var.c_str())) {
            variables_->set(var.c_str(), false);
        }
        return;
    }
    else if (!read_path.empty() && read_path[0]== '~') {
        // TODO deprecate
        read_path = read_path.substr(1);
        guid_ = guid;
        template_ = templ;
    }
    else {
        if (read_path.length() >= 2 &&
            ((read_path[0] == '/' && read_path[1] == '/') ||
            (read_path[0] == '@'))) {
            guid_ = {};
            template_ = {};
            property_ = {};
        }
        else {
            guid_ = guid;
            template_ = templ;
            property_ = property;
        }
    }

    ReplaceStaticVariables(read_path);
    ReadPath(read_path, guid_, property_, template_, skip_values, patch_type);
}

void XmlLookup::ReplaceStaticVariables(std::string& path)
{
    const auto variables = context_->GetVariables();
    if (!variables) {
        return;
    }

    const auto& mod_id = context_->GetModID();

    std::regex varRegex(R"([\$#][a-zA-Z_][\w\-\.]*)");
    std::smatch match;

    std::string result;
    std::string::const_iterator searchStart(path.cbegin());

    while (std::regex_search(searchStart, path.cend(), match, varRegex)) {
        result.append(searchStart, match[0].first);

        const auto match_str = match.str();
        const bool id_check = match_str.rfind("#", 0) == 0;
        const bool is_local = match_str.find('.') == match_str.npos;
        const auto full_name = (is_local && !id_check) ? (std::string{mod_id} + "." + match_str.substr(1)) : match_str.substr(1);

        const auto var = variables->find(full_name);
        if (var == variables->end()) {
            result += "false()";
            context_->Debug("Variable \'" + match_str.substr(0, 1) + full_name + "\' not found " + match_str, node_);
        }
        else if (str::equals_nocase(var->second, "false")) {
            result += "false()";
        }
        else if (str::equals_nocase(var->second, "true")) {
            result += "true()";
        }
        else {
            result += var->second;
        }

        searchStart = match[0].second;
    }

    if (!result.empty()) {
        if (searchStart != path.cend()) {
            result.append(searchStart, path.cend());
        }
        path = result;
    }
}

void XmlLookup::ReadPath(std::string prop_path,
                         std::string guid,
                         std::string property,
                         std::string temp,
                         bool skip_values,
                         const XmlPatchType patch_type)
{
    if (prop_path.find('&') != std::string::npos)
    {
        prop_path = std::regex_replace(prop_path, std::regex{"&gt;"}, ">");
        prop_path = std::regex_replace(prop_path, std::regex{"&lt;"}, "<");
    }

    if (guid.empty() && property.empty()) {
        // Rewrite path to use faster GUID lookup
        int g;
        // Matches stuff like this and extracts GUID //Assets[Asset/Values/Standard/GUID='102119']
        if (sscanf(prop_path.c_str(), "@%d", &g) > 0) {
            const auto match = std::string("@") + std::to_string(g);
            if (prop_path.rfind(match, 0) == 0) {
                guid = std::to_string(g);
                guid_ = std::to_string(g);
                speculative_path_type_ = SpeculativePathType::VALUES_CONTAINER;
                prop_path = prop_path.substr(match.length());
                if (patch_type == XmlPatchType::InfoTips) {
                    path_ = "//InfoTipData[Guid='" + guid + "']";
                }
                else {
                    path_ = "//Values[Standard/GUID='" + guid + "']";
                }
            }
            else {
                context_->Warn(LogType::XPathError, "Failed to construct speculative path lookup: \"" + prop_path + "\"", node_);
            }
        }
        else if (const auto asset_values = MatchAssetValuesGuidPath(prop_path)) {
            // //Asset[Values/Standard/GUID='1234']/Values... is the long form of @1234.
            // The GUID is kept as written so leading zeros still compare like the original XPath.
            guid                   = std::string{asset_values->guid};
            guid_                  = guid;
            raw_asset_guid_path_   = prop_path;
            speculative_path_type_ = SpeculativePathType::VALUES_CONTAINER;
            prop_path              = prop_path.substr(asset_values->length);
            path_                  = "//Asset/Values[Standard/GUID='" + guid + "']";
            slow_asset_guid_path_  = false;
        }
        else if (sscanf(prop_path.c_str(), "//Assets[Asset/Values/Standard/GUID='%d']", &g) > 0) {
            if (std::string("//Assets[Asset/Values/Standard/GUID='") + std::to_string(g) + "']"
                == prop_path) {
                guid                   = std::to_string(g);
                guid_                  = std::to_string(g);
                speculative_path_type_ = SpeculativePathType::ASSET_CONTAINER;
            }
        }
        else if (sscanf(prop_path.c_str(), "//Asset/Values[Standard/GUID='%d']", &g) > 0) {
            const auto match = std::string("//Asset/Values[Standard/GUID='") + std::to_string(g) + "']";
            if (prop_path.rfind(match, 0) == 0) {
                guid = std::to_string(g);
                guid_ = std::to_string(g);
                speculative_path_type_ = SpeculativePathType::VALUES_CONTAINER;
                prop_path = prop_path.substr(match.length());
                path_ = "//Asset/Values[Standard/GUID='" + guid + "']";
            }
            else {
                context_->Warn(LogType::XPathError, "Failed to construct speculative path lookup: \"" + prop_path + "\"", node_);
            }
        }
        else if (sscanf(prop_path.c_str(), "//Values[Standard/GUID='%d']", &g) > 0) {
            const auto match = std::string("//Values[Standard/GUID='") + std::to_string(g) + "']";
            if (prop_path.rfind(match, 0) == 0) {
                guid = std::to_string(g);
                guid_ = std::to_string(g);
                speculative_path_type_ = SpeculativePathType::VALUES_CONTAINER;
                prop_path = prop_path.substr(match.length());
                path_ = "//Values[Standard/GUID='" + guid + "']";
            }
            else {
                context_->Warn(LogType::XPathError, "Failed to construct speculative path lookup: \"" + prop_path + "\"", node_);
            }
        }
    }
    else if (!guid.empty()) {
        if (patch_type == XmlPatchType::InfoTips) {
            speculative_path_type_ = SpeculativePathType::VALUES_CONTAINER;
            path_                  = "//InfoTipData[Guid='" + guid + "']";
        }
        else if (skip_values) {
            speculative_path_type_ = SpeculativePathType::VALUES_CONTAINER;
            path_                  = "//Values[Standard/GUID='" + guid + "']";
        }
        else {
            speculative_path_type_ = SpeculativePathType::SINGLE_ASSET;
            path_                  = "//Asset[Values/Standard/GUID='" + guid + "']";
        }
    }
    else if (!property.empty()) {
        speculative_path_type_ = SpeculativePathType::VALUES_CONTAINER;
        path_                  = "//" + property + "[../../Values]";
    }

    if (prop_path.empty()) {
        prop_path = "/";
    }

    if (!temp.empty()) {
        speculative_path_type_ = SpeculativePathType::SINGLE_TEMPLATE;
        path_                  = "//Template[Name='" + temp + "']";
    }

    if ((!property.empty() || !guid.empty())  && prop_path.at(0) != '/') {
        if (prop_path.size() > 1 && prop_path.at(0) == '.' && prop_path.at(1) == '[') {
            // Support XPath 2.0 style .[Condition] by replacing it with self::node()[Condition]
            path_ += "/self::node()" + prop_path.substr(1);
        }
        else {
            path_ += "/" + prop_path;
        }
    }
    else {
        path_ += prop_path;
    }
    if (path_ == "/") {
        path_ = "/*";
    }
    if (path_.length() > 0) {
        if (path_[path_.length() - 1] == '/') {
            path_ = path_.substr(0, path_.length() - 1);
        }
    }

    if (!guid.empty() || !temp.empty() || !property.empty()) {
        if (speculative_path_type_ == SpeculativePathType::ASSET_CONTAINER) {
            speculative_path_ = "/";
        } else {
            speculative_path_ += prop_path;
        }

        if (speculative_path_ == "/") {
            speculative_path_ = "self::node()";
        }

        if (speculative_path_.length() > 0) {
            if (speculative_path_[speculative_path_.length() - 1] == '/') {
                speculative_path_ = speculative_path_.substr(0, speculative_path_.length() - 1);
            }
        }

        if (speculative_path_.find("/") == 0) {
            speculative_path_ = speculative_path_.substr(1);
        }
    }
}

XmlLookup::Result XmlLookup::Select(std::shared_ptr<pugi::xml_document> doc,
    std::optional<pugi::xml_node> lookup_origin,
    std::optional<pugi::xml_node>* assetNode,
    XmlOperationIndex* index) const
{
    if (slow_asset_guid_path_) {
        context_->TrackSlowOperation("asset-guid-predicate",
            "Slow XPath pattern \"//Asset[Values/Standard/GUID='…']\" scans the full asset tree. Prefer the GUID helper when possible.",
            node_);
    }

    // A union can contain a branch that escapes the indexed root (for example
    // A | /B), so preserve generic XPath evaluation for union expressions and
    // descendant searches.
    if (index && !index->IsMutating() && (!guid_.empty() || IsSimplePropertyName(property_)) &&
        speculative_path_.find("//") == std::string::npos &&
        speculative_path_.find('|') == std::string::npos) {
        try {
            auto indexed_path = speculative_path_;
            if (indexed_path.rfind("self::node()[", 0) == 0) {
                indexed_path.replace(0, std::strlen("self::node()"), "self::*");
            }
            else if (indexed_path.rfind(".[", 0) == 0) {
                indexed_path.replace(0, 1, "self::*");
            }
            pugi::xpath_query query{indexed_path.c_str(), variables_};
            if (query.return_type() == pugi::xpath_type_node_set) {
                std::vector<pugi::xpath_node> nodes;
                const auto hash_node = [](const pugi::xpath_node& node) {
                    return node.attribute() ? node.attribute().hash_value() : node.node().hash_value();
                };
                std::unordered_set<pugi::xpath_node, decltype(hash_node)> selected_nodes{0, hash_node};
                auto roots = !guid_.empty() ? index->FindGuid(doc, guid_, !raw_asset_guid_path_.empty())
                                            : index->FindProperty(doc, property_);
                if (!guid_.empty() && roots.empty()) {
                    // The generic lookup falls back to XPath, which can find nested assets.
                    return Select(doc, lookup_origin, assetNode, nullptr);
                }
                if (!guid_.empty() && raw_asset_guid_path_.empty() && roots.size() > 1) {
                    // Duplicate GUID lookup can prefer a previously searched group/asset.
                    return Select(doc, lookup_origin, assetNode, nullptr);
                }
                if (!guid_.empty() && raw_asset_guid_path_.empty()) {
                    const auto cached = (assetNode && *assetNode) ? FindAsset(guid_, **assetNode)
                                                                 : std::optional<pugi::xml_node>{};
                    if (!cached) {
                        CacheIndexedAsset(roots.front());
                    }
                }
                if (assetNode) {
                    *assetNode = roots.empty() ? std::optional<pugi::xml_node>{}
                                               : std::optional<pugi::xml_node>{AssetAncestor(roots.front())};
                }
                std::vector<pugi::xml_node> query_roots;
                for (auto root : roots) {
                    if (!raw_asset_guid_path_.empty()) {
                        for (auto values : root.children("Values")) {
                            query_roots.push_back(values);
                        }
                        continue;
                    }
                    if (!guid_.empty()) {
                        if (speculative_path_type_ == SpeculativePathType::ASSET_CONTAINER) {
                            do {
                                root = root.parent();
                            } while (root && !pugih::equals(root, "Assets"));
                        }
                        else if (speculative_path_type_ == SpeculativePathType::VALUES_CONTAINER) {
                            root = pugih::child(root, "Values");
                        }
                    }
                    if (!root) {
                        continue;
                    }
                    query_roots.push_back(root);
                }
                for (auto root : query_roots) {
                    for (auto selected : root.select_nodes(query)) {
                        if (selected_nodes.insert(selected).second) {
                            nodes.push_back(selected);
                        }
                    }
                }
                if (nodes.empty()) {
                    return {};
                }
                pugi::xpath_node_set result{nodes.data(), nodes.data() + nodes.size()};
                result.sort();
                return XmlLookup::Result{std::move(result)};
            }
        }
        catch (const pugi::xpath_exception& e) {
            context_->Error(LogType::XPathError, "Failed to parse path \"" + path_ + "\": " + e.what(), node_);
            return {};
        }
    }

    pugi::xpath_query query;
    auto node = PrepareLookupNode(doc, lookup_origin, &query, assetNode);
    if (node) {
        if (query.return_type() == pugi::xpath_type_node_set) {
            return node->select_nodes(query);
        }
        else if (query.return_type() == pugi::xpath_type_boolean) {
            return XmlLookup::Result{ query.evaluate_boolean(*node) };
        }
        else if (query.return_type() == pugi::xpath_type_number ||
                query.return_type() == pugi::xpath_type_string) {
            pugi::xml_node wrapper = doc->root().append_child("ModOpEval");
            wrapper.text().set(query.evaluate_string(*node).c_str());
            auto result = wrapper.select_nodes("self::node()/text()");
            return XmlLookup::Result{ result, doc->root(), wrapper };
        }
    }

    return {};
}

XmlOperation::XmlOperation(std::shared_ptr<XmlOperationContext> context, pugi::xml_node node,
                           const std::string& guid,
                           const std::string& property,
                           const std::string& templ) : context_(context)
{
    node_     = node;
    guid_     = guid;
    template_ = templ;
    property_ = property;
    variables_ = {};

    ReadType(node_);
}

void XmlOperation::ReadType(pugi::xml_node node)
{
    type_ = Type::None;
    skip_values_ = false;

    if (pugih::equals(node, "Include") ||
        pugih::equals(node, "Group")) {
        type_ = Type::Group;
    }
    else if (pugih::equals(node, "Asset")) {
        type_ = Type::Asset;
    }
    else if (pugih::equals(node, "Assets")) {
        type_ = Type::Assets;
    }

    bool shorthand_path_set = false;
    bool explicit_path_set = false;

    const auto setType = [this, &shorthand_path_set, &explicit_path_set](Type type, const char* path) {
        if (shorthand_path_set) {
            context_->Error(LogType::ModOpSyntax, "Cannot specify \"Path\" twice.", node_);
            return;
        }
        if (type_ != Type::None) {
            context_->Error(LogType::ModOpSyntax, "Cannot specify \"Type\" twice.", node_);
            return;
        }

        if (explicit_path_set) {
            context_->Error(LogType::ModOpSyntax, "Cannot specify \"Path\" twice.", node_);
        }
        shorthand_path_set = true;
        path_attribute_ = path;
        skip_values_ = true;
        type_ = type;
    };

    for (const auto& attr : node.attributes()) {
        if (pugih::equals(attr, "Type")) {
            const auto type = attr.as_string();

            if (type_ != Type::None) {
                context_->Error(LogType::ModOpSyntax, "Cannot specify \"Type\" twice.", node_);
                continue;
            }

            skip_values_ = false;
            if (str::equals_nocase(type, "add")) {
                type_ = Type::Add;
            } else if (str::equals_nocase(type, "assets")) {
                type_ = Type::Assets;
            } else if (str::equals_nocase(type, "addAfter")) {
                type_ = Type::AddNextSibling;
            } else if (str::equals_nocase(type, "addBefore")) {
                type_ = Type::AddPrevSibling;
            } else if (str::equals_nocase(type, "addNextSibling")) {
                type_ = Type::AddNextSibling;
            } else if (str::equals_nocase(type, "addPrevSibling")) {
                type_ = Type::AddPrevSibling;
            } else if (str::equals_nocase(type, "remove")) {
                type_ = Type::Remove;
            } else if (str::equals_nocase(type, "replace")) {
                type_ = Type::Replace;
            } else if (str::equals_nocase(type, "merge")) {
                type_ = Type::Merge;
            } else {
                type_ = Type::None;
                context_->Error(LogType::ModOpSyntax, std::string{ "Unknown ModOp " } + type, node_);
            }
        }
        else if (pugih::equals(attr, "Path")) {
            if (shorthand_path_set) {
                context_->Error(LogType::ModOpSyntax, "Cannot specify \"Path\" twice.", node_);
                continue;
            }

            explicit_path_set = true;
            path_attribute_ = attr.as_string();
        }
        else if (pugih::equals(attr, "Add")) {
            setType(Type::Add, attr.as_string());
        }
        else if (pugih::equals(attr, "Append")) {
            setType(Type::AddNextSibling, attr.as_string());
        }
        else if (pugih::equals(attr, "Prepend")) {
            setType(Type::AddPrevSibling, attr.as_string());
        }
        else if (pugih::equals(attr, "Remove")) {
            setType(Type::Remove, attr.as_string());
        }
        else if (pugih::equals(attr, "Replace")) {
            setType(Type::Replace, attr.as_string());
        }
        else if (pugih::equals(attr, "Merge")) {
            setType(Type::Merge, attr.as_string());
        }
    }

    if (type_ == Type::Add && path_attribute_.empty() && guid_.empty() && property_.empty() && template_.empty()) {
        type_ = Type::Assets;
    }
    if (type_ == Type::Add && path_attribute_ == "//Assets") {
        context_->Error(LogType::ModOpSyntax,
            "Type=\"add\" with Path=\"//Assets\" adds content to every Assets node", node_);
    }
}

void XmlOperation::CreateQueries(const XmlPatchType patch_type)
{
    if (type_ != Type::Remove) {
        nodes_ = node_.children();
    }

    if (type_ == Type::Assets || type_ == Type::Asset) {
        path_ = XmlLookup{"/AssetList/Groups[Group/Assets][last()]/Group[Assets][last()]/Assets[last()] | (/Group//Assets)[last()]", {}, {}, {}, &variables_, context_, node_, skip_values_, patch_type};
    }
    else {
        path_ = XmlLookup{path_attribute_, guid_, property_, template_, &variables_, context_, node_, skip_values_, patch_type};
    }

    condition_ = XmlLookup{pugih::attrib(node_, "Condition").as_string(), guid_, property_, template_, &variables_, context_, node_, skip_values_, patch_type};
    allow_no_match_ = pugih::attrib(node_, "AllowNoMatch");
    if (const auto max_repeat = pugih::attrib(node_, "MaxRepeat"); max_repeat) {
        max_repeat_ = std::clamp(str::fromchars(max_repeat.as_string(), 1), 1, 1000);
    }

    if (type_ != Type::Remove) {
        content_ = XmlLookup{pugih::attrib(node_, "Content").as_string(), guid_, property_, template_, &variables_, context_, node_, skip_values_, patch_type};
    }
}

std::optional<pugi::xml_node> XmlLookup::FindAsset(const std::string& guid, pugi::xml_node node, int speculate_position) const
{
    if (pugih::equals(node, "Asset")) {
        auto values = pugih::child(node, "Values");
        if (!values) {
            return {};
        }

        auto standard = pugih::child(values, "Standard");
        if (!standard) {
            return {};
        }

        auto GUID = pugih::child(standard, "GUID");
        if (!GUID) {
            return {};
        }

        if (GUID.text().get() != guid) {
            return {};
        }
        if (speculative_path_type_ == SpeculativePathType::ASSET_CONTAINER) {
            auto parent = node.parent();
            while (parent && !pugih::equals(parent, "Assets")) {
                parent = parent.parent();
            }
            if (pugih::equals(parent, "Assets")) {
                return parent;
            }
            return {};
        } else if (speculative_path_type_ == SpeculativePathType::VALUES_CONTAINER) {
            return values;
        } else {
            return node;
        }
    }

    if (speculate_position == 0) {
        // first group level
        auto& last_search = LastAssetSearch();
        if (last_search) {
            for (pugi::xml_node n : node.children()) {
                if (n == last_search) {
                    if (auto found = FindAsset(guid, n, speculate_position - 1); found) {
                        last_search = n;
                        return found;
                    }
                }
            }
        }
        for (pugi::xml_node n : node.children()) {
            if (n != last_search) {
                if (auto found = FindAsset(guid, n, speculate_position - 1); found) {
                    last_search = n;
                    return found;
                }
            }
        }
    }
    else {
        // normal asset finding
        for (pugi::xml_node n : node.children()) {
            if (auto found = FindAsset(guid, n, speculate_position - 1); found) {
                return found;
            }
        }
    }

    return {};
}

std::optional<pugi::xml_node> XmlLookup::FindTemplate(const std::string& temp, pugi::xml_node node) const
{
    if (pugih::equals(node, "Template")) {
        auto template_name = pugih::child(node, "Name");
        if (!template_name) {
            return {};
        }

        if (template_name.text().get() != temp) {
            return {};
        }

        return node;
    }

    for (pugi::xml_node n : node.children()) {
        if (auto found = FindTemplate(temp, n); found) {
            return found;
        }
    }

    return {};
}

std::optional<pugi::xml_node> XmlLookup::FindTemplate(std::shared_ptr<pugi::xml_document> doc,
                                                      const std::string& temp) const
{
    return FindTemplate(temp, doc->root());
}

std::optional<pugi::xml_node> XmlLookup::PrepareLookupNode(
    std::shared_ptr<pugi::xml_document> doc,
    std::optional<pugi::xml_node> lookup_origin,
    pugi::xpath_query* query,
    std::optional<pugi::xml_node>* assetNode) const
{
    std::optional<pugi::xml_node> root{};

    if (!guid_.empty() && raw_asset_guid_path_.empty()) {
        auto cached = (assetNode && *assetNode) ? FindAsset(guid_, **assetNode) : std::optional<pugi::xml_node>{};
        auto node = cached ? cached : FindAsset(guid_, doc->root());

        if (assetNode) {
            *assetNode = node;
        }
        root = node;
    }
    else if (!template_.empty()) {
        root = FindTemplate(doc, template_);
    }

    auto& path = root ? speculative_path_ : (raw_asset_guid_path_.empty() ? path_ : raw_asset_guid_path_);
    if (!root) {
        root = lookup_origin ? *lookup_origin : *doc;
    }

    try {
        *query = pugi::xpath_query{ path.c_str(), variables_ };
    }
    catch (const pugi::xpath_exception& e) {
        context_->Error(LogType::XPathError, "Failed to parse path \"" + path_ + "\": " + e.what(), node_);
        return {};
    }

    return root;
}

pugi::xpath_node_set XmlLookup::ReadGuidNodes(std::shared_ptr<pugi::xml_document> doc, std::optional<pugi::xml_node>* assetNode) const
{
    pugi::xpath_node_set results;
    std::optional<pugi::xml_node> node;

    if (!guid_.empty()) {
        try {
            auto cached = (assetNode && *assetNode) ? FindAsset(guid_, **assetNode) : std::optional<pugi::xml_node>{};
            node = cached ? cached : FindAsset(guid_, doc->root());
            if (node) {
                if (speculative_path_ != "*") {
                    results = node->select_nodes(speculative_path_.c_str());
                }
            }
        } catch (const pugi::xpath_exception& e) {
            context_->Error(LogType::NodeNotFound, "Speculative path failed to find node with path \"" + GetPath() +
                       "\" " + speculative_path_, node_);
            context_->Error(LogType::XPathError, e.what());
        }
    }

    if (assetNode) {
        *assetNode = node;
    }
    return results;
}

pugi::xpath_node_set XmlLookup::ReadTemplateNodes(std::shared_ptr<pugi::xml_document> doc) const
{
    pugi::xpath_node_set results;
    if (!template_.empty()) {
        try {
            auto node = FindTemplate(doc, template_);
            if (node && speculative_path_ != "*") {
                results = node->select_nodes(speculative_path_.c_str());
            }
        } catch (const pugi::xpath_exception& e) {
            context_->Error(LogType::NodeNotFound, "Speculative path failed to find node with path \"" + GetPath() +
                       "\" " + speculative_path_, node_);
            context_->Error(LogType::XPathError, e.what());
        }
    }
    return results;
}

void XmlOperation::Apply(std::shared_ptr<pugi::xml_document> doc, XmlPatchType patch_type,
    const bool log_times, XmlOperationIndex* index)
{
    index_ = patch_type == XmlPatchType::Assets ? index : nullptr;
    auto start = std::chrono::high_resolution_clock::now();
    auto logTime = [&start, &log_times, this](const char* group = "ModOp") {
        if (log_times) {
            auto end = std::chrono::high_resolution_clock::now();
            auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
            this->context_->Debug("Time: {}ms {} ({}:{})", duration, group,
                this->context_->GetGenericPath(), this->context_->GetLine(node_));
        }
    };

    CreateQueries(patch_type);

    std::optional<pugi::xml_node> cached_node;
    if (GetType() == XmlOperation::Type::None || !CheckCondition(doc, cached_node)) {
        return logTime(type_ == Type::Group ? "Group" : type_ == Type::Asset ? "Asset" : "ModOp");
    }

    if (type_ == Type::Group) {
        int remaining_repeats = max_repeat_;
        do {
            const bool log_times_group = log_times && remaining_repeats == max_repeat_;
            for (auto& modop : group_) {
                modop.Apply(doc, patch_type, log_times_group, index_);
            }
            remaining_repeats--;
        } while (remaining_repeats > 0 && CheckCondition(doc, cached_node));

        if (!group_.empty() && group_[0].context_ != this->context_) {
            // special handling for top-level ModOps of an included file
            // the time is logged twice, once for the include and once for top-level of the original file
            auto end = std::chrono::high_resolution_clock::now();
            auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
            this->context_->Debug("Time: {}ms {} ({}:{})", duration, "Group", group_[0].context_->GetGenericPath(), 0);
        }

        logTime("Group");
        return;
    }

    std::optional<pugi::xml_node> wrapper;
    std::vector<pugi::xml_node> content_nodes;
    XmlLookup::Result content_result;
    if (nodes_ && content_.IsEmpty()) {
        content_nodes.insert(content_nodes.end(), nodes_->begin(), nodes_->end());
    }
    else if (GetType() != XmlOperation::Type::Remove && !content_.IsEmpty()) {
        content_result = FetchModOpContent(content_, doc, {}, nodes_, content_nodes, wrapper, ".//ModOpContent");
        if (content_result.IsEmpty()) {
            return logTime(type_ == Type::Asset ? "Asset" : "ModOp");
        }
    }

    xmlops8::XmlLookup::Result results;
    context_->Debug("Looking up {}", path_.GetPath());
    try {
        results = path_.Select(doc, {}, &cached_node, index_);
    }
    catch (const pugi::xpath_exception &e) {
        context_->Error(LogType::XPathError, "Failed to select path \"" + path_.GetPath() + "\": " + e.what());
        content_result.free();
        if (wrapper) {
            if (index_) index_->RemoveSubtree(*wrapper);
            doc->remove_child(*wrapper);
        }
        return logTime(type_ == Type::Asset ? "Asset" : "ModOp");
    }

    if (results.IsEmpty()) {
        if (allow_no_match_) {
            context_->Debug("No matching node for Path \"{}\"", path_.GetPath());
        }
        else {
            context_->Warn(LogType::NodeNotFound, "No matching node for Path \"" + path_.GetPath() + "\"", node_);
        }
        results.free();
        content_result.free();
        if (wrapper) {
            if (index_) index_->RemoveSubtree(*wrapper);
            doc->remove_child(*wrapper);
        }
        return logTime(type_ == Type::Asset ? "Asset" : "ModOp");
    }

    const auto& targets = results.Nodes();
    if (targets.size() > kMaxModOpTargets) {
        context_->Error(LogType::ExcessiveTargets,
            "ModOp Path \"" + path_.GetPath() + "\" selected " + std::to_string(targets.size()) +
            " nodes; refusing to modify more than 5000 targets", node_);
        results.free();
        content_result.free();
        if (wrapper) {
            if (index_) index_->RemoveSubtree(*wrapper);
            doc->remove_child(*wrapper);
        }
        return logTime(type_ == Type::Asset ? "Asset" : "ModOp");
    }
    const bool replace = type_ == Type::Replace;
    const bool filter_overlaps = (replace || type_ == Type::Remove) && targets.size() > 1;
    const bool check_content = replace && !content_result.IsEmpty();
    std::vector<bool> covered_targets;
    std::optional<pugi::xml_document> content_snapshot;
    if (filter_overlaps || check_content) {
        // Plan against the original tree while every XPath node handle is still valid.
        std::unordered_set<pugi::xml_node_struct*> selected;
        selected.reserve(targets.size());
        for (auto target : targets) {
            const auto node = target.node();
            if (node.parent()) {
                selected.insert(node.internal_object());
            }
        }

        const auto within_target = [&selected](pugi::xml_node node) {
            for (; node; node = node.parent()) {
                if (selected.count(node.internal_object())) {
                    return true;
                }
            }
            return false;
        };

        if (filter_overlaps) {
            covered_targets.resize(targets.size());
            for (size_t i = 0; i < targets.size(); ++i) {
                covered_targets[i] = within_target(targets[i].node().parent());
            }
        }
        if (check_content) {
            // Keep borrowed content alive outside the document being edited.
            pugi::xml_node snapshot_root;
            for (auto& node : content_nodes) {
                if (within_target(node)) {
                    if (!snapshot_root) {
                        snapshot_root = content_snapshot.emplace().append_child("Content");
                    }
                    node = snapshot_root.append_copy(node);
                }
            }
        }
    }

    for (size_t i = 0; i < targets.size(); ++i) {
        if (!covered_targets.empty() && covered_targets[i]) {
            continue;
        }
        pugi::xml_node game_node = targets[i].node();
        IndexMutation index_mutation{index_, doc, game_node, type_, content_nodes};

        if (GetType() == XmlOperation::Type::Merge) {
            ModOpMerge(doc, game_node, content_nodes, cached_node, patch_type);
        } else if (GetType() == XmlOperation::Type::AddNextSibling) {
            for (auto &&node : content_nodes) {
                game_node = pugih::copy_after(node, game_node);
                ResolveModValue(doc, game_node, cached_node, patch_type);
                if (index_) index_->AddSubtree(game_node);
            }
        } else if (GetType() == XmlOperation::Type::AddPrevSibling) {
            for (auto &&node : content_nodes) {
                auto result_node = pugih::copy_before(node, game_node);
                ResolveModValue(doc, result_node, cached_node, patch_type);
                if (index_) index_->AddSubtree(result_node);
            }
        } else if (GetType() == XmlOperation::Type::Add || GetType() == XmlOperation::Type::Assets) {
            ModOpAdd(doc, game_node, content_nodes, cached_node, patch_type);
        } else if (GetType() == XmlOperation::Type::Asset) {
            if (content_nodes.empty()) {
                context_->Warn(LogType::ModOpSyntax, "Asset has no content", node_);
                continue;
            }

            // remove attributes like Condition
            pugi::xml_node parent = content_nodes.front().parent();
            parent.remove_attributes();

            ModOpAdd(doc, game_node, {parent}, cached_node, patch_type);
        } else if (GetType() == XmlOperation::Type::Remove) {
            pugih::remove(game_node);
        } else if (GetType() == XmlOperation::Type::Replace) {
            // Keep the original before the new nodes while resolving their ModValues.
            auto parent = game_node.parent();
            const auto next_sibling = game_node.next_sibling();
            for (auto &node : content_nodes) {
                auto result_node = next_sibling
                    ? parent.insert_copy_before(node, next_sibling)
                    : parent.append_copy(node);
                ResolveModValue(doc, result_node, cached_node, patch_type);
                if (index_) index_->AddSubtree(result_node);
            }
            pugih::remove(game_node);
        }
    }

    if (wrapper) {
        if (index_) index_->RemoveSubtree(*wrapper);
        doc->remove_child(*wrapper);
    }
    logTime(type_ == Type::Asset ? "Asset" : "ModOp");

    results.free();
    content_result.free();
}

std::vector<XmlOperation> XmlOperation::GetXmlOperations(
    std::shared_ptr<XmlOperationContext> doc,
    const fs::path& /*game_path*/,
    std::optional<pugi::xml_object_range<pugi::xml_node_iterator>> nodes)
{
    if (!doc) {
        return {};
    }

    std::set<fs::path> active_includes{doc->GetPath().lexically_normal()};
    return ReadXmlOperations(doc, nodes, active_includes);
}

std::vector<XmlOperation> XmlOperation::ReadXmlOperations(
    std::shared_ptr<XmlOperationContext> doc,
    std::optional<pugi::xml_object_range<pugi::xml_node_iterator>> nodes,
    std::set<fs::path>& active_includes)
{
    if (!nodes) {
        auto root = doc->GetRoot();
        if (!root) {
            return {};
        }
        nodes = root.children();
    }

    std::vector<XmlOperation> mod_operations;
    for (pugi::xml_node node : *nodes) {
        if (node.type() == pugi::xml_node_type::node_element) {
            if (node.attribute("Skip")) {
                continue;
            }

            if (pugih::equals(node, "ModOp")) {
                const auto guid = GetXmlPropString(node, "GUID");
                const auto temp = GetXmlPropString(node, "Template");
                const auto property = GetXmlPropString(node, "Property");
                std::vector<std::string> guids;
                if (!temp.empty() + !guid.empty() + !property.empty() > 1) {
                    doc->Error(LogType::ModOpSyntax, "You can use only one of `GUID`, `Property` or `Template`", node);
                }
                if (!guid.empty()) {
                    std::vector<std::string> guids = str::split(guid, ',');
                    for (auto g : guids) {
                        mod_operations.emplace_back(doc, node, g.data(), "", "");
                    }
                }
                else if (!property.empty()) {
                    mod_operations.emplace_back(doc, node, "", property, "");
                }
                else {
                    mod_operations.emplace_back(doc, node, "", "", temp);
                }
            }
            else if (pugih::equals(node, "Asset") || pugih::equals(node, "Assets")) {
                mod_operations.emplace_back(doc, node, "", "", "");
            }
            else if (pugih::equals(node, "Group")) {
                auto group_op = XmlOperation{doc, node};
                group_op.group_ = ReadXmlOperations(doc, node.children(), active_includes);
                mod_operations.push_back(group_op);
            }
            else if (pugih::equals(node, "Include")) {
                auto file = GetXmlPropString(node, "File");
                std::replace(file.begin(), file.end(), '\\', '/');
                fs::path relative_include_path;
                if (file.rfind("/", 0) == 0) {
                    relative_include_path = file.substr(1);
                } else {
                    relative_include_path = (doc->GetPath().parent_path() / file).lexically_normal();
                }

                const auto include_key = relative_include_path.lexically_normal();
                if (active_includes.count(include_key)) {
                    doc->Error(LogType::ModOpSyntax, "Circular include: " + include_key.string(), node);
                    continue;
                }

                auto group_op = XmlOperation{doc, node};
                const auto include_context = doc->OpenInclude(relative_include_path);
                if (!include_context || include_context->GetGenericPath().empty()) {
                    doc->Error(LogType::FileOpen, "Include file missing or empty: " + relative_include_path.string(), node);
                }
                else {
                    active_includes.insert(include_key);
                    group_op.group_ = ReadXmlOperations(include_context, {}, active_includes);
                    active_includes.erase(include_key);
                    mod_operations.push_back(group_op);
                }
            }
        }
    }

    return mod_operations;
}

std::vector<XmlOperation> XmlOperation::GetXmlOperationsFromFile(const fs::path&    file_path,
                                                                 std::string_view   mod_id,
                                                                 const std::map<std::string, std::string>* variables,
                                                                 const fs::path&    game_path,
                                                                 const fs::path&    mod_path)
{
    const auto mod_relative_path = file_path.lexically_relative(mod_path);
    return GetXmlOperations(std::make_shared<XmlOperationContext>
        (mod_relative_path, mod_path, mod_id, variables),
        game_path);
}

static void MergeFlags(pugi::xml_node node, const pugi::char_t* insert, bool remove = false)
{
    const std::string_view originalFlags = node.child_value();

    const auto insertFlags = str::split(insert, ';');
    auto flags = str::split(originalFlags, ';');

    for (const auto& insertFlag : insertFlags) {
        const auto iter = std::find(flags.begin(), flags.end(), insertFlag);
        const auto found = iter != flags.end();

        if (!found && !remove) {
            flags.emplace_back(insertFlag);
        }
        else if (found && remove) {
            flags.erase(iter);
        }
    }

    if (originalFlags.empty()) {
        node.prepend_child(pugi::xml_node_type::node_pcdata);
    }
    node.first_child().set_value(str::join(flags, ';', 50).c_str());
}

static bool IsModItemDirective(pugi::xml_attribute attr)
{
    return pugih::equals(attr, "Merge") || pugih::equals(attr, "Append") || pugih::equals(attr, "Prepend");
}

static void ConvertModItemToItem(pugi::xml_node item)
{
    item.set_name("Item");
    for (auto attr = item.first_attribute(); attr;) {
        auto next = attr.next_attribute();
        if (IsModItemDirective(attr)) {
            item.remove_attribute(attr);
        }
        attr = next;
    }
}

static void MergeProperties(pugi::xml_node game_node, pugi::xml_node patching_node, bool keyed_item)
{
    for (pugi::xml_attribute &attr : patching_node.attributes()) {
        if (keyed_item && IsModItemDirective(attr)) {
            continue;
        }
        if (auto at = game_node.find_attribute(
                [attr](auto x) { return std::string(x.name()) == attr.name(); });
            at) {
            game_node.remove_attribute(at);
        }

        game_node.append_attribute(attr.name()).set_value(attr.value());
    }
}

pugi::xml_node XmlOperation::ResolveModValue(std::shared_ptr<pugi::xml_document> doc,
    pugi::xml_node game_node, std::optional<pugi::xml_node>& cached_node, const XmlPatchType patch_type,
    const bool first_level) {

    const bool is_mod_value = game_node.first_attribute() && pugih::equals(game_node, "ModValue");

    if (!is_mod_value && game_node.first_child()) {
        auto child = game_node.first_child();

        while (child) {
            child = ResolveModValue(doc, child, cached_node, patch_type, false);
        }

        return game_node.next_sibling();
    }
    else if (is_mod_value) {
        for (pugi::xml_attribute &attr : game_node.attributes()) {
            if (pugih::equals(attr, "Merge")) {
                MergeFlags(game_node.parent(), attr.as_string());
                return pugih::remove(game_node);
            }
            else if (pugih::equals(attr, "Remove")) {
                MergeFlags(game_node.parent(), attr.as_string(), true);
                return pugih::remove(game_node);
            }
            else if (pugih::equals(attr, "Insert")) {
                auto lookup = XmlLookup{attr.as_string(), {}, {}, {}, &variables_, context_, node_, true, patch_type};

                std::optional<pugi::xml_node> wrapper;
                std::vector<pugi::xml_node> content_nodes;
                auto content_result = FetchModOpContent(lookup, doc, game_node.parent(), game_node.children(),
                    content_nodes, wrapper, ".//ModValueContent");
                // TODO cached_node
                if (content_result.IsEmpty()) {
                    content_result.free();
                    return pugih::remove(game_node);
                }

                bool selects_ancestor = false;
                for (const auto& selected : content_result.Nodes()) {
                    for (auto ancestor = game_node; ancestor && !selects_ancestor; ancestor = ancestor.parent()) {
                        selects_ancestor = (selected.node() == ancestor);
                    }
                }
                if (selects_ancestor) {
                    context_->Warn(LogType::XPathError, "\"" + lookup.GetPath() + "\" selects the ModValue's own parent", node_);
                    if (wrapper) {
                        if (index_) index_->RemoveSubtree(*wrapper);
                        doc->remove_child(*wrapper);
                    }
                    content_result.free();
                    return pugih::remove(game_node);
                }

                auto parent = game_node.parent();

                pugi::xml_document content_snapshot;
                if (!game_node.first_child()) {
                    // Cleaning the destination can remove selected text nodes from the same parent.
                    auto snapshot_root = content_snapshot.append_child("Content");
                    for (auto& node : content_nodes) {
                        node = snapshot_root.append_copy(node);
                    }
                }

                pugih::remove_non_element_children(parent, "ModValue");

                if (!content_nodes.empty()) {
                    auto node_to_insert = content_nodes.begin();

                    if (!game_node.first_child()) {
                        // Copy only the XPath selection, not the source's remaining siblings.
                        // Those siblings can include the destination and its unresolved ModValue.
                        auto position = game_node;
                        for (const auto& node : content_nodes) {
                            position = pugih::copy_after(node, position);
                        }
                    }
                    else {
                        // Note: it's a bit hacky, but we know that a game_node with childs means we're wrapped, and that meands node_to_insert siblings can be merged
                        RecursiveMerge(doc, parent, *node_to_insert, cached_node, patch_type);
                    }
                }
                else {
                    context_->Warn(LogType::NodeNotFound, "Nothing matches \"" + lookup.GetPath() + "\"");
                }

                if (wrapper) {
                    if (index_) index_->RemoveSubtree(*wrapper);
                    doc->remove_child(*wrapper);
                }

                content_result.free();
                return pugih::remove(game_node);
            }
        }

        return game_node.next_sibling();
    }

    return {};
}

void XmlOperation::RecursiveMerge(std::shared_ptr<pugi::xml_document> doc,
    pugi::xml_node game_node, pugi::xml_node patching_node, std::optional<pugi::xml_node>& cached_node, const XmlPatchType patch_type)
{
    if (!patching_node) {
        return;
    }

    const auto find_node_with_name = [](pugi::xml_node game_node, auto name, int index) -> pugi::xml_node {
        int found = 0;
        auto children = game_node.children();
        for (pugi::xml_node cur_node : children) {
            if (pugih::equals(cur_node, name)) {
                if (found == index) {
                    return cur_node;
                }
                else {
                    found++;
                }
            }
        }
        return {};
    };

    if (pugih::contains_type(patching_node, pugi::xml_node_type::node_element)) {
        // TODO create tests for comment behavior
        patching_node = pugih::skip_type(patching_node, pugi::xml_node_type::node_pcdata);
    }
    if (pugih::contains_type(game_node, pugi::xml_node_type::node_element)) {
        game_node = pugih::skip_type(game_node, pugi::xml_node_type::node_pcdata);
    }

    auto root_node = game_node;
    std::map<std::string, int> indexer;
    bool indexing_allowed = true;
    for (auto cur_node = patching_node; cur_node; cur_node = cur_node.next_sibling()) {
        const auto name = cur_node.name();
        indexer.try_emplace(name, 0);
        const int index = indexer[name]++;

        bool keyed_item = false;

        if (cur_node.first_attribute() && pugih::equals(cur_node, "ModItem")) {
            if (const auto& item_xpath = pugih::attrib(cur_node, "Merge"); item_xpath) {
                keyed_item = true;
                indexing_allowed = false;

                // construct "Item[Key='Value']" from either Key or Key='Value'
                const std::string_view item_xpath_str = item_xpath.as_string();
                const bool short_path = item_xpath_str.find("=") == std::string_view::npos;
                std::string xpath_query;

                if (short_path) {
                    const auto& key_child = pugih::child(cur_node, item_xpath_str.data());
                    const auto& value = std::string{ key_child.child_value() };
                    xpath_query = str::concat("Item[", item_xpath_str, "='", value, "']");
                }
                else {
                    xpath_query = str::concat("Item[", item_xpath_str, "]");
                }

                try {
                    game_node = root_node.select_node(xpath_query.c_str()).node();
                }
                catch (const std::exception& e) {
                    // TODO not found is OK, are there other errors?
                    context_->Warn(LogType::NodeNotFound, "ModItem \"" + xpath_query + "\" not found: " + e.what(), cur_node);
                }

                if (!game_node) {
                    const auto append = pugih::attrib(cur_node, "Append");
                    const auto placement = append ? append : pugih::attrib(cur_node, "Prepend");
                    if (placement) {
                        xpath_query = str::concat("Item[", placement.as_string(), "]");
                        const auto description = str::concat("ModItem ", placement.name(), "=\"", xpath_query, "\" not found");
                        pugi::xml_node anchor;
                        try {
                            anchor = root_node.select_node(xpath_query.c_str()).node();
                        }
                        catch (const std::exception& e) {
                            context_->Warn(LogType::NodeNotFound, description + ": " + e.what(), cur_node);
                        }
                        if (anchor) {
                            auto item = append ? pugih::copy_after(cur_node, anchor) : pugih::copy_before(cur_node, anchor);
                            ConvertModItemToItem(item);
                        }
                        else {
                            context_->Warn(LogType::NodeNotFound, description, cur_node);
                        }
                        continue;
                    }
                }
            }
            else {
                context_->Warn(LogType::ModOpSyntax, "ModItem needs attribute 'Merge'", cur_node);
            }
        }
        else if (!indexing_allowed) {
            context_->Warn(LogType::ModOpSyntax, std::string{name} + " is not allowed after ModItem", cur_node);
            continue;
        }
        else {
            game_node = find_node_with_name(root_node, cur_node.name(), index);
        }

        if (game_node) {
            if (cur_node.type() == pugi::xml_node_type::node_pcdata) {
                game_node.set_value(cur_node.value());
            } else {
                MergeProperties(game_node, cur_node, keyed_item);
                RecursiveMerge(doc, game_node, cur_node.first_child(), cached_node, patch_type);
            }
        }
        else {
            auto item = root_node.append_copy(cur_node);
            if (keyed_item) {
                ConvertModItemToItem(item);
            }
            ResolveModValue(doc, item, cached_node, patch_type);
            if (index_) index_->AddSubtree(item);
        }
    }
}

void XmlOperation::ModOpAdd(std::shared_ptr<pugi::xml_document> doc,
    pugi::xml_node game_node,
    const std::vector<pugi::xml_node>& content_nodes,
    std::optional<pugi::xml_node>& cached_node,
    const XmlPatchType patch_type)
{
    for (auto& node : content_nodes) {
        // TODO if node.name == Asset
        if (auto base_asset = node.child("BaseAssetGUID"); base_asset) {
            auto base_guid = base_asset.child_value();
            auto lookup = XmlLookup{{}, base_guid, {}, {}, nullptr, context_, node_, false, XmlPatchType::Assets};

            context_->Debug("Looking up {}", lookup.GetPath());
            xmlops8::XmlLookup::Result results;
            try {
                results = lookup.Select(doc, {}, &cached_node, index_);
            }
            catch (const pugi::xpath_exception &e) {
                context_->Error(LogType::XPathError, "Failed to select path \"" + lookup.GetPath() + "\": " + e.what());
                continue;
            }

            if (results.IsEmpty()) {
                context_->Warn(LogType::NodeNotFound, "BaseAssetGUID not found \"" + lookup.GetPath() + "\"", base_asset);
            }

            for (auto& base_node : results.Nodes()) {
                auto result_node = pugih::copy_after(node, base_node.node());
                ResolveModValue(doc, result_node, cached_node, patch_type);
                if (index_) index_->AddSubtree(result_node);
            }

            results.free();
        }
        else {
            auto result_node = game_node.append_copy(node);
            ResolveModValue(doc, result_node, cached_node, patch_type);
            if (index_) index_->AddSubtree(result_node);
        }
    }
}

void XmlOperation::ModOpMerge(std::shared_ptr<pugi::xml_document> doc,
    pugi::xml_node game_node,
    const std::vector<pugi::xml_node>& content_nodes,
    std::optional<pugi::xml_node>& cached_node,
    const XmlPatchType patch_type) {
    if (!content_nodes.empty() && content_nodes.size() == 1 &&
        pugih::equals(*content_nodes.begin(), game_node.name())) {
        // legacy merge
        // skip single container if it's named same as the target node
        RecursiveMerge(doc, game_node.parent(), *content_nodes.begin(), cached_node, patch_type);
    }
    else if (!content_nodes.empty()) {
        RecursiveMerge(doc, game_node, *content_nodes.begin(), cached_node, patch_type);
    }
}

[[nodiscard]] XmlLookup::Result XmlOperation::FetchModOpContent(XmlLookup lookup,
    std::shared_ptr<pugi::xml_document> doc, std::optional<pugi::xml_node> lookup_origin,
    std::optional<pugi::xml_object_range<pugi::xml_node_iterator>> wrapping_nodes,
    std::vector<pugi::xml_node>& output, std::optional<pugi::xml_node>& output_wrapper,
    const char* content_tag)
{
    if (lookup.IsEmpty() || !content_tag) {
        return XmlLookup::Result();
    }

    auto result = lookup.Select(doc, lookup_origin, nullptr, index_);
    if (result.IsEmpty()) {
        context_->Warn(LogType::NodeNotFound, "Content \"" + lookup.GetPath() + "\" not found", node_); // TODO node_
        return XmlLookup::Result();
    }

    if (wrapping_nodes && wrapping_nodes->begin() != wrapping_nodes->end()) {
        output_wrapper = doc->append_child("ModOpTemp");
        for (auto& node : result.Nodes()) {
            for (auto wrapper_node = wrapping_nodes->begin(); wrapper_node != wrapping_nodes->end(); wrapper_node++) {

                output_wrapper->append_copy(*wrapper_node);
            }
            auto mod_op_content = output_wrapper->select_node(content_tag);
            if (!mod_op_content) {
                context_->Warn(LogType::ModOpSyntax, "ModOps with 'Content' attribute must be empty or contain '<ModOpContent />'", node_); // TODO node_
                break;
            }
            else {
                auto skip_parent = pugih::attrib(mod_op_content.node(), "SkipParent");
                if (skip_parent) {
                    pugih::copies_after(node.node().first_child(), mod_op_content.node());
                }
                else {
                    pugih::copy_after(node.node(), mod_op_content.node());
                }

                pugih::remove(mod_op_content.node());
            }
        }
        output.insert(output.end(), output_wrapper->children().begin(), output_wrapper->children().end());
        if (index_) index_->AddSubtree(*output_wrapper);
    }
    else {
        for (auto& node : result.Nodes()) {
            output.push_back(node.node());
        }
    }

    return result;
}

bool XmlOperation::CheckCondition(std::shared_ptr<pugi::xml_document> doc, std::optional<pugi::xml_node>& cachedNode)
{
    if (condition_.IsEmpty()) {
        return true;
    }
    
    auto result = condition_.Select(doc, {}, &cachedNode, index_);
    const bool matching = result.IsMatch();
    result.free();
    if (condition_.IsNegative() == matching) {
        context_->Debug("Condition {} ({}) doesn't match in {} ({}:{})", condition_.GetPath(), matching, context_->GetModID(),
                   context_->GetGenericPath(), context_->GetLine(node_));
        return false;
    }

    return true;
}

}
