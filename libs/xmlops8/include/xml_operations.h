#pragma once

#include "pugixml.hpp"
#include "xml_operations_log.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace xmlops8 {

class XmlOperationIndex
{
public:
    void BeginMutation(std::shared_ptr<pugi::xml_document> doc);
    void EndMutation() { --mutation_depth_; }
    [[nodiscard]] bool IsMutating() const { return mutation_depth_ != 0; }
    void AddSubtree(pugi::xml_node node);
    void RemoveSubtree(pugi::xml_node node);
    [[nodiscard]] std::vector<pugi::xml_node> FindGuid(std::shared_ptr<pugi::xml_document> doc,
        const std::string& guid, bool raw_xpath = false);
    [[nodiscard]] std::vector<pugi::xml_node> FindProperty(std::shared_ptr<pugi::xml_document> doc,
        const std::string& property);

private:
    bool built_ = false;
    size_t mutation_depth_ = 0;
    std::weak_ptr<pugi::xml_document> document_;
    using node_map_t = std::unordered_map<pugi::xml_node_struct*, pugi::xml_node>;
    std::unordered_map<std::string, node_map_t> guids_;
    std::unordered_map<std::string, node_map_t> properties_;
    std::unordered_set<pugi::xml_node_struct*> values_containers_;

    void Build(std::shared_ptr<pugi::xml_document> doc);
    void AddAsset(pugi::xml_node asset);
    void RemoveAsset(pugi::xml_node asset);
};

enum XmlPatchType {
    Generic, // not used atm
    Assets,
    InfoTips
};

class XmlOperationContext
{
public:
    using offset_data_t = std::vector<ptrdiff_t>;
    using include_loader_t = std::function<std::shared_ptr<XmlOperationContext>(const fs::path&)>;

    XmlOperationContext(const fs::path& mod_relative_path,
                        const fs::path& mod_base_path,
                        std::string_view mod_id,
                        const std::map<std::string, std::string>* variables);
    XmlOperationContext(const char* buffer, size_t size,
                        const fs::path& doc_path,
                        std::string_view mod_id,
                        const std::map<std::string, std::string>* variables,
                        std::optional<include_loader_t> include_loader = {});

    [[nodiscard]] std::shared_ptr<XmlOperationContext> OpenInclude(const fs::path& file_path) const;

    void SetLoader(include_loader_t loader) { include_loader_ = loader; }

    [[nodiscard]] size_t GetLine(pugi::xml_node node) const { return GetLine(node.offset_debug()); }
    [[nodiscard]] size_t GetLine(ptrdiff_t offset) const;

    [[nodiscard]] std::shared_ptr<pugi::xml_document> GetDoc() const { return doc_; }
    [[nodiscard]] pugi::xml_node GetRoot() const;
    [[nodiscard]] fs::path GetPath() const { return doc_path_; }
    [[nodiscard]] const std::string& GetGenericPath() const { return doc_path_; }
    [[nodiscard]] const std::map<std::string, std::string>* GetVariables() const { return variables_; }
    [[nodiscard]] const std::string& GetModID() const { return mod_id_; };

    template<typename... Args> void Debug(std::string_view msg, const Args &... args) const;
    void Debug(std::string_view msg, pugi::xml_node node) const;
    void Warn(LogType type, std::string_view msg, pugi::xml_node node = {}) const;
    void Error(LogType type, std::string_view msg, pugi::xml_node node = {}) const;

    void TrackSlowOperation(std::string_view pattern, std::string_view warning, pugi::xml_node node = {}) const;
    void LogSlowOperationSummary() const;
    [[nodiscard]] size_t GetSlowOperationCount() const;

    [[nodiscard]] static bool ReadFile(const fs::path& file_path, std::vector<char>& buffer, size_t& size);

private:
    struct SlowOperationState {
        size_t count = 0;
        bool summary_logged = false;
        std::set<std::string> warned_patterns;
    };

    std::filesystem::path mod_base_path_;

    const std::string mod_id_;
    const std::map<std::string, std::string>* variables_;

    std::shared_ptr<pugi::xml_document> doc_;
    offset_data_t offset_data_;
    std::optional<include_loader_t> include_loader_;
    std::string doc_path_;
    std::shared_ptr<SlowOperationState> slow_operations_ = std::make_shared<SlowOperationState>();

    [[nodiscard]] static offset_data_t BuildOffsetData(const char* buffer, size_t size);
};

class XmlLookup
{
public:
    class Result
    {
    public:
        Result() {};
        Result(bool value) : boolean_(value) {};
        Result(
            pugi::xpath_node_set nodes,
            pugi::xml_node wrapper_parent = {},
            std::optional<pugi::xml_node> temporary = {}) :
            wrapper_parent_(wrapper_parent), nodes_(nodes), temporary_(temporary) {};
        void free();

        [[nodiscard]] bool IsEmpty() const { return nodes_.empty(); };
        [[nodiscard]] const pugi::xpath_node_set& Nodes() const { return nodes_; };
        [[nodiscard]] bool IsMatch() const { return boolean_ || !nodes_.empty(); };

    private:
        pugi::xml_node wrapper_parent_ = {};
        pugi::xpath_node_set nodes_;
        std::optional<pugi::xml_node> temporary_;
        bool boolean_ = false;
    };

    XmlLookup();
    XmlLookup(const std::string& path,
              const std::string& guid,
              const std::string& property,
              const std::string& templ,
              pugi::xpath_variable_set* variables,
              std::shared_ptr<XmlOperationContext> context,
              pugi::xml_node node,
              const bool skip_values,
              const XmlPatchType patch_type);

    /// @brief Select XPath nodes.
    /// @param lookup_origin local XPath root
    /// @param assetNode Start search here. Resulting asset is stored back.
    [[nodiscard]] XmlLookup::Result Select(std::shared_ptr<pugi::xml_document> doc,
        std::optional<pugi::xml_node> lookup_origin = {},
        std::optional<pugi::xml_node>* assetNode = nullptr,
        XmlOperationIndex* index = nullptr) const;

    [[nodiscard]] bool IsEmpty() const { return empty_path_; };
    [[nodiscard]] bool IsNegative() const { return negative_; };
    [[nodiscard]] const std::string& GetPath() const { return path_; };
    [[nodiscard]] bool IsModId() const { return mod_id_; };

private:
    std::shared_ptr<XmlOperationContext> context_;
    pugi::xml_node node_;
    pugi::xpath_variable_set* variables_;

    bool empty_path_;
    bool negative_;
    std::string path_;
    std::string guid_;
    std::string property_;
    std::string template_;
    bool mod_id_ = false;
    bool slow_asset_guid_path_ = false;
    std::string raw_asset_guid_path_;

    enum SpeculativePathType {
        NONE,
        SINGLE_ASSET,
        VALUES_CONTAINER,
        ASSET_CONTAINER,
        SINGLE_TEMPLATE,
    };

    std::string speculative_path_;
    SpeculativePathType speculative_path_type_ = SpeculativePathType::NONE;

    void ReplaceStaticVariables(std::string& path);
    void ReadPath(std::string path, std::string guid, std::string property, std::string templ, bool skip_values, const XmlPatchType patch_type);

    [[nodiscard]] std::optional<pugi::xml_node> FindAsset(const std::string& guid, pugi::xml_node node, int speculate_position = 2) const;
    [[nodiscard]] std::optional<pugi::xml_node> FindTemplate(const std::string& temp, pugi::xml_node node) const;
    [[nodiscard]] std::optional<pugi::xml_node> FindTemplate(std::shared_ptr<pugi::xml_document> doc, const std::string& templ) const;

    [[nodiscard]] std::optional<pugi::xml_node> PrepareLookupNode(
        std::shared_ptr<pugi::xml_document> doc,
        std::optional<pugi::xml_node> lookup_origin,
        pugi::xpath_query* query,
        std::optional<pugi::xml_node>* assetNode) const;

    /// @brief Select XPath nodes via Values/Standard/GUID.
    /// @param assetNode Start search here. Resulting asset is stored back.
    [[nodiscard]] pugi::xpath_node_set ReadGuidNodes(std::shared_ptr<pugi::xml_document> doc,
        std::optional<pugi::xml_node>* assetNode) const;
    [[nodiscard]] pugi::xpath_node_set ReadTemplateNodes(std::shared_ptr<pugi::xml_document> doc) const;
};

class XmlOperation
{
public:
    enum Type { None, Asset, Assets, Add, AddNextSibling, AddPrevSibling, Remove, Replace, Merge, Group };

    XmlOperation(std::shared_ptr<XmlOperationContext> doc, pugi::xml_node node,
                 const std::string& guid = "",
                 const std::string& property = "",
                 const std::string& templ = "");

    [[nodiscard]] Type GetType() const { return type_; }

    void Apply(std::shared_ptr<pugi::xml_document> doc, const XmlPatchType patch_type = XmlPatchType::Assets,
        const bool log_times = true, XmlOperationIndex* index = nullptr);

public:
    static std::vector<XmlOperation> GetXmlOperations(
        std::shared_ptr<XmlOperationContext> doc,
        const fs::path&     game_path,
        std::optional<pugi::xml_object_range<pugi::xml_node_iterator>> nodes = {});
    static std::vector<XmlOperation> GetXmlOperationsFromFile(
        const fs::path&     file_path,
        std::string_view    mod_id,
        const std::map<std::string, std::string>* variables,
        const fs::path&     game_path,
        const fs::path&     mod_path);

private:
    static std::vector<XmlOperation> ReadXmlOperations(
        std::shared_ptr<XmlOperationContext> doc,
        std::optional<pugi::xml_object_range<pugi::xml_node_iterator>> nodes,
        std::set<fs::path>& active_includes);

    Type        type_;
    bool        skip_values_;
    std::string path_attribute_;

    XmlLookup   path_;
    bool        allow_no_match_ = false;
    int         max_repeat_ = 1;
    XmlLookup   condition_;
    XmlLookup   content_;
    pugi::xpath_variable_set variables_;

    std::optional<pugi::xml_object_range<pugi::xml_node_iterator>> nodes_;

    std::shared_ptr<XmlOperationContext> context_;
    pugi::xml_node node_;
    std::string guid_;
    std::string property_;
    std::string template_;

    std::vector<XmlOperation> group_;
    XmlOperationIndex* index_ = nullptr;

    /// @brief Check Condition XPath. Can use GUID attribute.
    //         True when nodes are found.
    //         Can be negated with `!`.
    /// @param assetNode Returns GUID asset if found.
    [[nodiscard]] bool CheckCondition(std::shared_ptr<pugi::xml_document> doc, std::optional<pugi::xml_node>& assetNode);

    // Standard ModOps

    void ModOpAdd(std::shared_ptr<pugi::xml_document> doc, pugi::xml_node game_node, const std::vector<pugi::xml_node>& content_nodes,
        std::optional<pugi::xml_node>& cached_node, const XmlPatchType patch_type);
    void ModOpMerge(std::shared_ptr<pugi::xml_document> doc, pugi::xml_node game_node, const std::vector<pugi::xml_node>& content_nodes,
        std::optional<pugi::xml_node>& cached_node, const XmlPatchType patch_type);

    // Inline ModOps

    pugi::xml_node ResolveModValue(std::shared_ptr<pugi::xml_document> doc, pugi::xml_node game_node, std::optional<pugi::xml_node>& cached_node, const XmlPatchType patch_type, const bool first_level = true);

    // Helpers

    /// @return false on no match found or parse errors
    [[nodiscard]] XmlLookup::Result FetchModOpContent(XmlLookup lookup,
        std::shared_ptr<pugi::xml_document> doc, std::optional<pugi::xml_node> lookup_origin,
        std::optional<pugi::xml_object_range<pugi::xml_node_iterator>> wrapping_nodes,
        std::vector<pugi::xml_node>& output, std::optional<pugi::xml_node>& output_wrapper,
        const char* content_tag);
    void RecursiveMerge(std::shared_ptr<pugi::xml_document> doc, pugi::xml_node game_node, pugi::xml_node patching_node, std::optional<pugi::xml_node>& cached_node, const XmlPatchType patch_type);

    void CreateQueries(const XmlPatchType patch_type);
    void ReadType(pugi::xml_node node);
    [[nodiscard]] static std::string GetXmlPropString(pugi::xml_node node, const std::string& prop_name)
    {
        return node.attribute(prop_name.c_str()).as_string();
    }
};

}
