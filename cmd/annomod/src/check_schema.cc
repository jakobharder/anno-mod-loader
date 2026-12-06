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
        // UI groups organize options without defining an option value or default.
        auto& options = value["modinfo-schema"]["oneOf"][1]["properties"]["Options"]["patternProperties"]["^.*$"]["anyOf"];
        options.push_back({{"type", "object"}, {"required", {"type"}},
                           {"properties", {{"type", {{"const", "group"}}}}}});
        // Keep the upstream snapshot intact while completing its documented Anno 117 vocabulary.
        auto& schema = value["modinfo-schema"];
        auto& properties117 = schema["oneOf"][1]["properties"];
        properties117["Dependencies"]["properties"]["Incompatible"] = {
            {"type", "array"}, {"items", {{"$ref", "#/definitions/ModID"}}}};
        for (const auto* field : {"OptionalDependencies", "out", "bundle"})
            properties117[field] = schema["oneOf"][0]["properties"][field];
        for (const auto* name : {"ModName", "Description"}) {
            auto localized = schema["definitions"][name];
            localized["type"] = "object";
            for (const auto* language : {"ChineseSimplified", "ChineseTraditional", "Brazilian"})
                localized["properties"][language] = {{"type", {"string", "null"}}};
            schema["definitions"][std::string{name} + "117"] = std::move(localized);
        }
        for (const auto* field : {"Category", "ModName", "Description"})
            properties117[field] = {{"$ref", std::string{"#/definitions/"} + (std::string{field} == "Description" ? "Description117" : "ModName117")}};
        return value;
    }();
    return data;
}
std::string lower(std::string value) {
    for (auto& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return value;
}

void checkMetadata(Module& mod, Report& report, const std::string& forcedGame) {
    const auto before = report.diagnostics.size();
    std::vector<std::set<std::string>> keys;
    try {
        // Validate the bytes independently of JSON syntax; do not guess a legacy encoding.
        try { (void)Json(annobuild::readFile(mod.metadata)).dump(); }
        catch (const Json::type_error& error) {
            report.complete = false;
            report.add("metadata-encoding", "warning", mod.metadata, 1,
                "Metadata is not UTF-8. Metadata-dependent checks were skipped; game-loader support for this encoding is unverified.\n" + std::string{error.what()});
            return;
        }
        mod.info = annobuild::readJson(mod.metadata, [&](int, Json::parse_event_t event, Json& value) {
            if (event == Json::parse_event_t::object_start) keys.emplace_back();
            else if (event == Json::parse_event_t::object_end) keys.pop_back();
            else if (event == Json::parse_event_t::key && !keys.back().insert(value.get<std::string>()).second)
                report.add("metadata-duplicate-key", "error", mod.metadata, 1, "Duplicate JSON property: " + value.get<std::string>());
            return true;
        });
    } catch (const std::exception& error) { report.add("metadata-json", "error", mod.metadata, 1, error.what()); return; }
    if (!mod.info.is_object()) { report.add("metadata-schema", "error", mod.metadata, 1, "Expected a metadata object."); return; }
    auto anno = mod.info.value("Anno", Json(7));
    if (anno == 7) mod.game = "1800";
    else if (anno == 8) mod.game = "117";
    else if (anno == 5) mod.game = "2070";
    else { report.add("metadata-game", "error", mod.metadata, 1, "Anno must be integer 5, 7 or 8."); return; }
    if (!anno.is_number_integer()) { report.add("metadata-game", "error", mod.metadata, 1, "Anno must be an integer."); return; }
    if (!forcedGame.empty() && mod.game != forcedGame) {
        report.add("metadata-game", "error", mod.metadata, 1, "Metadata game does not match --game " + forcedGame + "."); return;
    }
    if (mod.info.contains("ModID") && mod.info["ModID"].is_string()) mod.id = mod.info["ModID"];
    const auto& schema = rules()["modinfo-schema"];
    std::vector<std::string> errors, warnings;
    // Choose the game branch explicitly for useful errors rather than oneOf noise.
    auto gameSchema = schema["oneOf"][mod.game == "117" ? 1 : 0];
    if (mod.game == "2070") {
        gameSchema["required"] = {"Anno", "ModID", "Version"};
        for (const auto* field : {"Category", "ModName"}) gameSchema["properties"][field] = {{"type", "object"}};
    }
    checkSchema(mod.info, gameSchema, schema["definitions"], "$", errors, warnings);
    for (const auto& warning : warnings) report.add("metadata-unknown-property", "warning", mod.metadata, 1, warning);
    for (const auto& error : errors) {
        const bool dlc = error.rfind("$/DLCDependencies:", 0) == 0 || error.rfind("$/DLCDependencies/", 0) == 0;
        report.add(dlc ? "metadata-dlc" : "metadata-schema", dlc ? "warning" : "error", mod.metadata, 1, error);
    }
    if (mod.id.find_first_not_of(" \t\r\n") == std::string::npos)
        report.add("metadata-id", "error", mod.metadata, 1, "ModID must not be empty.");
    if (mod.game == "2070") {
        if (!mod.info.contains("Anno")) report.add("metadata-game", "error", mod.metadata, 1, "Anno: 5 is mandatory for 2070.");
        if (!mod.info.contains("Version") || !mod.info["Version"].is_string() ||
            !std::regex_match(mod.info["Version"].get<std::string>(), std::regex(R"([0-9]+\.[0-9]+\.[0-9]+)")))
            report.add("metadata-version", "error", mod.metadata, 1, "2070 requires Version in MAJOR.Minor.patch format.");
        for (const auto* key : {"ModDependencies", "Dependencies", "LoadAfterIds"})
            if (mod.info.contains(key) && !mod.info[key].is_null() && !mod.info[key].empty())
                report.add("metadata-unsupported", "error", mod.metadata, 1, "2070 does not support " + std::string{key} + ".");
    }
    mod.valid = !mod.id.empty() && std::none_of(report.diagnostics.begin() + before, report.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic["severity"] == "error"; });
}

void reportMetadata(const Module& mod, const Report& metadata, Report& report) {
    report.complete &= metadata.complete;
    for (const auto* code : {"metadata-invalid", "metadata-dlc", "metadata-unknown-property", "metadata-encoding"}) {
        const bool error = std::string{code} == "metadata-invalid";
        std::string details;
        for (const auto& diagnostic : metadata.diagnostics) {
            const auto group = diagnostic["severity"] == "error" ? "metadata-invalid" : diagnostic["code"].get<std::string>();
            if (group != code) continue;
            if (!details.empty()) details += "\n";
            details += diagnostic.value("details", diagnostic["message"].get<std::string>());
        }
        if (!details.empty()) report.add(code, error ? "error" : "warning", mod.metadata, 1,
            (error ? "Invalid modinfo:\n" : "Modinfo warnings:\n") + details);
    }
}

// The vocabulary used by the pinned editor schema, not a general JSON Schema engine.
void checkSchema(const Json& value, const Json& schema, const Json& definitions,
                 const std::string& pointer, std::vector<std::string>& errors, std::vector<std::string>& warnings) {
    auto error = [&](const std::string& message) { errors.push_back(pointer + ": " + message); };
    if (schema.contains("$ref")) {
        checkSchema(value, definitions.at(schema["$ref"].get<std::string>().substr(14)), definitions, pointer, errors, warnings);
        return;
    }
    for (const auto* key : {"anyOf", "oneOf"}) if (schema.contains(key)) {
        size_t matches = 0;
        std::vector<std::string> best, bestWarnings, matchedWarnings;
        bool haveBest = false;
        for (const auto& alternative : schema[key]) {
            std::vector<std::string> candidate, candidateWarnings;
            checkSchema(value, alternative, definitions, pointer, candidate, candidateWarnings);
            if (candidate.empty()) {
                if (!matches || candidateWarnings.size() < matchedWarnings.size()) matchedWarnings = candidateWarnings;
                ++matches;
            }
            if (!haveBest || candidate.size() < best.size()) {
                best = candidate;
                bestWarnings = candidateWarnings;
                haveBest = true;
            }
        }
        if (!matches) {
            errors.insert(errors.end(), best.begin(), best.end());
            warnings.insert(warnings.end(), bestWarnings.begin(), bestWarnings.end());
        } else {
            warnings.insert(warnings.end(), matchedWarnings.begin(), matchedWarnings.end());
            if (std::string(key) == "oneOf" && matches != 1) error("must match exactly one allowed form");
        }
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
            checkSchema(value[i], schema["items"], definitions, pointer + "/" + std::to_string(i), errors, warnings);
    if (value.is_object()) {
        if (schema.contains("minProperties") && value.size() < schema["minProperties"].get<size_t>()) error("must not be empty");
        if (schema.contains("required")) for (const auto& key : schema["required"])
            if (!value.contains(key.get<std::string>())) error("missing " + key.get<std::string>());
        for (auto it = value.begin(); it != value.end(); ++it) {
            bool matched = false;
            if (schema.contains("properties") && schema["properties"].contains(it.key())) {
                matched = true;
                checkSchema(it.value(), schema["properties"][it.key()], definitions, pointer + "/" + it.key(), errors, warnings);
            }
            if (schema.contains("patternProperties")) for (auto pattern = schema["patternProperties"].begin(); pattern != schema["patternProperties"].end(); ++pattern)
                if (std::regex_search(it.key(), std::regex(pattern.key()))) {
                    matched = true;
                    checkSchema(it.value(), pattern.value(), definitions, pointer + "/" + it.key(), errors, warnings);
                }
            if (!matched && schema.value("additionalProperties", true) == false) warnings.push_back(pointer + ": unknown property " + it.key());
        }
    }
}
}
