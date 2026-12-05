#include "check.h"
#include "cmd/annomod/check_data.h"
#include <algorithm>
#include <regex>

namespace annocheck {
const Json& rules() {
    static const auto data = [] {
        auto value = Json::parse(checkDataJson);
        // The editor snapshot accidentally nests these schema keywords under properties.
        auto& group = value["modinfo-schema"]["oneOf"][1]["properties"]["Dependencies"]["properties"]["Require"]["items"]["anyOf"][2];
        group = {{"type", "object"}, {"additionalProperties", false}, {"required", {"oneOf"}},
                 {"properties", {{"oneOf", {{"$ref", "#/definitions/ModOrDlcIDs"}}}}}};
        auto& intervals = value["modinfo-schema"]["definitions"]["GuidRanges"]["items"]["oneOf"][1]["patternProperties"];
        intervals = {{"^-?[0-9]+(--?[0-9]+)?$", {{"type", "string"}, {"minLength", 1}}}};
        return value;
    }();
    return data;
}
std::string lower(std::string value) {
    for (auto& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return value;
}
size_t lineAt(const std::string& text, ptrdiff_t offset) {
    return 1 + std::count(text.begin(), text.begin() + std::min(text.size(), static_cast<size_t>(std::max<ptrdiff_t>(offset, 0))), '\n');
}

// The vocabulary used by the pinned editor schema, not a general JSON Schema engine.
void checkSchema(const Json& value, const Json& schema, const Json& definitions,
                 const std::string& pointer, std::vector<std::string>& errors) {
    auto error = [&](const std::string& message) { errors.push_back(pointer + ": " + message); };
    if (schema.contains("$ref")) {
        checkSchema(value, definitions.at(schema["$ref"].get<std::string>().substr(14)), definitions, pointer, errors);
        return;
    }
    for (const auto* key : {"anyOf", "oneOf"}) if (schema.contains(key)) {
        size_t matches = 0;
        std::vector<std::string> best;
        for (const auto& alternative : schema[key]) {
            std::vector<std::string> candidate;
            checkSchema(value, alternative, definitions, pointer, candidate);
            if (candidate.empty()) ++matches;
            if (best.empty() || candidate.size() < best.size()) best = candidate;
        }
        if (!matches) errors.insert(errors.end(), best.begin(), best.end());
        else if (std::string(key) == "oneOf" && matches != 1) error("must match exactly one allowed form");
    }
    if (schema.contains("type")) {
        auto types = schema["type"].is_array() ? schema["type"] : Json::array({schema["type"]});
        bool matches = false;
        for (const auto& type : types) {
            matches |= (type == "object" && value.is_object()) || (type == "array" && value.is_array()) ||
                (type == "string" && value.is_string()) || (type == "number" && value.is_number()) ||
                (type == "integer" && value.is_number_integer()) || (type == "null" && value.is_null()) ||
                (type == "boolean" && value.is_boolean());
        }
        if (!matches) { error("expected " + types.dump()); return; }
    }
    if (schema.contains("enum") && std::find(schema["enum"].begin(), schema["enum"].end(), value) == schema["enum"].end())
        error("expected one of " + schema["enum"].dump());
    if (schema.contains("const") && value != schema["const"]) error("expected " + schema["const"].dump());
    if (value.is_string()) {
        const auto text = value.get<std::string>();
        if (schema.contains("minLength") && text.size() < schema["minLength"].get<size_t>()) error("must not be empty");
        if (schema.contains("pattern") && !std::regex_search(text, std::regex(schema["pattern"].get<std::string>())))
            error("does not match " + schema["pattern"].get<std::string>());
    }
    if (value.is_array() && schema.contains("items"))
        for (size_t i = 0; i < value.size(); ++i)
            checkSchema(value[i], schema["items"], definitions, pointer + "/" + std::to_string(i), errors);
    if (value.is_object()) {
        if (schema.contains("minProperties") && value.size() < schema["minProperties"].get<size_t>()) error("must not be empty");
        if (schema.contains("required")) for (const auto& key : schema["required"])
            if (!value.contains(key.get<std::string>())) error("missing " + key.get<std::string>());
        for (auto it = value.begin(); it != value.end(); ++it) {
            bool matched = false;
            if (schema.contains("properties") && schema["properties"].contains(it.key())) {
                matched = true;
                checkSchema(it.value(), schema["properties"][it.key()], definitions, pointer + "/" + it.key(), errors);
            }
            if (schema.contains("patternProperties")) for (auto pattern = schema["patternProperties"].begin(); pattern != schema["patternProperties"].end(); ++pattern)
                if (std::regex_search(it.key(), std::regex(pattern.key()))) {
                    matched = true;
                    checkSchema(it.value(), pattern.value(), definitions, pointer + "/" + it.key(), errors);
                }
            if (!matched && schema.value("additionalProperties", true) == false) error("unknown property " + it.key());
        }
    }
}
}
