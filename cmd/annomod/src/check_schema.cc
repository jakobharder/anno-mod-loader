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

namespace {
std::string propertyPointer(const std::string& parent, const std::string& key) {
    std::string result = parent + "/";
    for (char c : key) result += c == '~' ? "~0" : c == '/' ? "~1" : std::string(1, c);
    return result;
}
// Index keys in the original, already validated JSONC, retaining byte offsets.
// Track object/array paths so repeated names and strings in comments or values
// cannot point a warning at the wrong property.
class MetadataLocations {
    const std::string& text;
    size_t position = 0;
    void skip() {
        while (position < text.size()) {
            if (text[position] == ' ' || text[position] == '\t' || text[position] == '\r' || text[position] == '\n') ++position;
            else if (text.compare(position, 2, "//") == 0) {
                while (position < text.size() && text[position] != '\n' && text[position] != '\r') ++position;
            } else if (text.compare(position, 2, "/*") == 0) {
                position = text.find("*/", position + 2) + 2;
            } else break;
        }
    }
    std::string string() {
        const auto start = position++;
        while (position < text.size()) {
            const auto c = text[position++];
            if (c == '\\') ++position;
            else if (c == '"') break;
        }
        return Json::parse(text.substr(start, position - start)).get<std::string>();
    }
    void value(const std::string& pointer) {
        skip();
        offsets.try_emplace(pointer, position);
        if (text[position] == '{' || text[position] == '[') {
            const bool object = text[position++] == '{';
            const char end = object ? '}' : ']';
            size_t index = 0;
            std::set<std::string> seen;
            skip();
            while (text[position] != end) {
                std::string child;
                if (object) {
                    const auto offset = position;
                    child = propertyPointer(pointer, string());
                    if (!seen.insert(child).second) duplicates.emplace_back(child, offset);
                    offsets[child] = offset;
                    skip();
                    ++position; // colon
                } else child = pointer + "/" + std::to_string(index++);
                value(child);
                skip();
                if (text[position] == ',') { ++position; skip(); }
            }
            ++position;
        } else if (text[position] == '"') (void)string();
        else while (position < text.size() && text[position] != ',' && text[position] != '}' &&
                    text[position] != ']' && text[position] != '/' &&
                    text[position] != ' ' && text[position] != '\t' && text[position] != '\r' && text[position] != '\n') ++position;
    }
public:
    std::map<std::string, size_t> offsets;
    std::vector<std::pair<std::string, size_t>> duplicates;
    explicit MetadataLocations(const std::string& source) : text(source) {
        if (text.compare(0, 3, "\xef\xbb\xbf") == 0) position = 3;
        value("$");
    }
};
}

size_t Report::metadataLine(const fs::path& file, std::string pointer) {
    const auto text = annobuild::readFile(file);
    if (!metadataOffsets.contains(file)) metadataOffsets[file] = MetadataLocations(text).offsets;
    const auto& offsets = metadataOffsets.at(file);
    while (!offsets.contains(pointer) && pointer != "$") pointer = pointer.substr(0, pointer.rfind('/'));
    return lineAt(file, text, offsets.at(pointer));
}

void checkMetadata(Module& mod, Report& report, const std::string& forcedGame) {
    const auto before = report.diagnostics.size();
    const auto text = annobuild::readFile(mod.metadata);
    try {
        // Validate the bytes independently of JSON syntax; do not guess a legacy encoding.
        try { (void)Json(text).dump(); }
        catch (const Json::type_error& error) {
            report.complete = false;
            std::smatch byte;
            const std::string evidence = error.what();
            const auto offset = std::regex_search(evidence, byte, std::regex(R"(at index ([0-9]+))")) ? std::stoull(byte[1]) : 0;
            report.add("metadata-encoding", "warning", mod.metadata, report.lineAt(mod.metadata, text, offset),
                "Metadata is not UTF-8; metadata-dependent checks were skipped.",
                "Metadata is not UTF-8. Metadata-dependent checks were skipped; game-loader support for this encoding is unverified.\n" + std::string{error.what()});
            return;
        }
        mod.info = annobuild::readJson(mod.metadata);
    } catch (const std::exception& error) {
        const std::string evidence = error.what();
        std::smatch location;
        size_t line = 1;
        if (std::regex_search(evidence, location, std::regex(R"(at line ([0-9]+), column ([0-9]+))")))
            line = std::stoull(location[1]);
        else if (evidence.rfind("Unterminated JSONC comment", 0) == 0) {
            // Locate the unclosed comment in the original bytes, ignoring strings
            // and line comments that may contain the same marker.
            bool quoted = false;
            for (size_t i = 0; i + 1 < text.size(); ++i) {
                if (quoted) {
                    if (text[i] == '\\') ++i;
                    else if (text[i] == '"') quoted = false;
                } else if (text[i] == '"') quoted = true;
                else if (text.compare(i, 2, "//") == 0) {
                    while (i + 1 < text.size() && text[i + 1] != '\r' && text[i + 1] != '\n') ++i;
                } else if (text.compare(i, 2, "/*") == 0) {
                    const auto end = text.find("*/", i + 2);
                    if (end == std::string::npos) { line = report.lineAt(mod.metadata, text, i); break; }
                    i = end + 1;
                }
            }
        }
        auto reason = evidence;
        const auto detail = reason.find(": ", reason.find("parse_error"));
        if (detail != std::string::npos) reason = reason.substr(detail + 2);
        report.add("metadata-json", "error", mod.metadata, line, "Malformed modinfo JSON: " + reason, evidence);
        return;
    }
    const MetadataLocations locations(text);
    for (const auto& [pointer, offset] : locations.duplicates) {
        const auto name = Json::json_pointer(pointer.substr(1)).back();
        report.add("metadata-duplicate-key", "error", mod.metadata, report.lineAt(mod.metadata, text, offset),
            "Duplicate modinfo property " + Json(name).dump() + ".", pointer);
    }
    const auto add = [&](const std::string& code, const std::string& severity,
                         const std::string& pointer, const std::string& message, const std::string& details = "") {
        report.add(code, severity, mod.metadata, report.metadataLine(mod.metadata, pointer), message, details);
    };
    if (!mod.info.is_object()) { add("metadata-schema", "error", "$", "Expected a metadata object."); return; }
    auto anno = mod.info.value("Anno", Json(7));
    if (anno == 7) mod.game = "1800";
    else if (anno == 8) mod.game = "117";
    else if (anno == 5) mod.game = "2070";
    else { add("metadata-game", "error", "$/Anno", "Anno must be integer 5, 7 or 8."); return; }
    if (!anno.is_number_integer()) { add("metadata-game", "error", "$/Anno", "Anno must be an integer."); return; }
    if (!forcedGame.empty() && mod.game != forcedGame) {
        add("metadata-game", "error", "$/Anno", "Metadata game does not match --game " + forcedGame + "."); return;
    }
    if (mod.info.contains("ModID") && mod.info["ModID"].is_string()) mod.id = mod.info["ModID"];
    const auto& schema = rules()["modinfo-schema"];
    std::vector<SchemaIssue> errors;
    std::vector<SchemaWarning> warnings;
    // Choose the game branch explicitly for useful errors rather than oneOf noise.
    auto gameSchema = schema["oneOf"][mod.game == "117" ? 1 : 0];
    if (mod.game == "2070") {
        gameSchema["required"] = {"Anno", "ModID", "Version"};
        for (const auto* field : {"Category", "ModName"}) gameSchema["properties"][field] = {{"type", "object"}};
    }
    checkSchema(mod.info, gameSchema, schema["definitions"], "$", errors, warnings);
    if (!warnings.empty()) {
        std::set<std::string> reported;
        for (const auto& warning : warnings) {
            if (!reported.insert(warning.pointer).second) continue;
            const auto line = report.lineAt(mod.metadata, text, locations.offsets.at(warning.pointer));
            // Distinct properties can have the same name and line in compact JSON.
            report.diagnostics.push_back({{"code", "metadata-unknown-property"}, {"severity", "warning"},
                {"file", mod.metadata.generic_u8string()}, {"line", line},
                {"message", "Unknown modinfo property " + Json(warning.property).dump() + "."}});
        }
    }
    for (const auto& error : errors) {
        const auto& pointer = error.pointer;
        const bool dlc = pointer == "$/DLCDependencies" || pointer.rfind("$/DLCDependencies/", 0) == 0;
        auto reason = error.message;
        if (pointer == "$/Version" && reason.rfind("does not match ", 0) == 0)
            reason = "expected two or three dot-separated numeric components";
        if (pointer == "$/ModID" && reason.rfind("does not match ", 0) == 0)
            reason = "expected lowercase letters, digits and single hyphens, starting with a letter";
        const auto label = pointer == "$" ? "modinfo" : "Modinfo property " + Json(pointer.substr(2)).dump();
        auto message = label + ": " + reason;
        if (mod.info.contains(Json::json_pointer(pointer.substr(1)))) {
            const auto& value = mod.info.at(Json::json_pointer(pointer.substr(1)));
            auto found = value.is_object() ? "an object" : value.is_array() ? "an array" : value.dump();
            if (found.size() > 120) found = found.substr(0, 117) + "...";
            message += "; found " + found;
        }
        add(dlc ? "metadata-dlc" : "metadata-schema", dlc ? "warning" : "error", pointer,
            message, pointer + ": " + error.message);
    }
    const auto invalidField = [&](const std::string& pointer) {
        return std::any_of(errors.begin(), errors.end(), [&](const auto& issue) { return issue.pointer == pointer; });
    };
    if (mod.id.find_first_not_of(" \t\r\n") == std::string::npos && !invalidField("$/ModID"))
        add("metadata-id", "error", "$/ModID", "ModID must not be empty.");
    if (mod.game == "2070") {
        if (!mod.info.contains("Anno")) add("metadata-game", "error", "$/Anno", "Anno: 5 is mandatory for 2070.");
        if (!invalidField("$/Version") && (!mod.info.contains("Version") || !mod.info["Version"].is_string() ||
            !std::regex_match(mod.info["Version"].get<std::string>(), std::regex(R"([0-9]+\.[0-9]+\.[0-9]+)"))))
            add("metadata-version", "error", "$/Version", "2070 requires Version in MAJOR.Minor.patch format.");
        for (const auto* key : {"ModDependencies", "Dependencies", "LoadAfterIds"})
            if (mod.info.contains(key) && !mod.info[key].is_null() && !mod.info[key].empty())
                add("metadata-unsupported", "error", propertyPointer("$", key), "2070 does not support " + std::string{key} + ".");
    }
    mod.valid = !mod.id.empty() && std::none_of(report.diagnostics.begin() + before, report.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic["severity"] == "error"; });
}

void reportMetadata(const Module& mod, const Report& metadata, Report& report) {
    report.complete &= metadata.complete;
    for (auto diagnostic : metadata.diagnostics) {
        if (diagnostic["severity"] == "error") {
            diagnostic["metadataCode"] = diagnostic["code"];
            diagnostic["code"] = "metadata-invalid";
        }
        report.diagnostics.push_back(std::move(diagnostic));
    }
}

// The vocabulary used by the pinned editor schema, not a general JSON Schema engine.
void checkSchema(const Json& value, const Json& schema, const Json& definitions,
                 const std::string& pointer, std::vector<SchemaIssue>& errors, std::vector<SchemaWarning>& warnings) {
    auto error = [&](const std::string& message) { errors.push_back({pointer, message}); };
    if (schema.contains("$ref")) {
        checkSchema(value, definitions.at(schema["$ref"].get<std::string>().substr(14)), definitions, pointer, errors, warnings);
        return;
    }
    for (const auto* key : {"anyOf", "oneOf"}) if (schema.contains(key)) {
        size_t matches = 0;
        std::vector<SchemaIssue> best;
        std::vector<SchemaWarning> bestWarnings, matchedWarnings;
        bool haveBest = false;
        for (const auto& alternative : schema[key]) {
            std::vector<SchemaIssue> candidate;
            std::vector<SchemaWarning> candidateWarnings;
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
            if (!value.contains(key.get<std::string>()))
                errors.push_back({propertyPointer(pointer, key.get<std::string>()), "missing required property"});
        for (auto it = value.begin(); it != value.end(); ++it) {
            bool matched = false;
            if (schema.contains("properties") && schema["properties"].contains(it.key())) {
                matched = true;
                checkSchema(it.value(), schema["properties"][it.key()], definitions, propertyPointer(pointer, it.key()), errors, warnings);
            }
            if (schema.contains("patternProperties")) for (auto pattern = schema["patternProperties"].begin(); pattern != schema["patternProperties"].end(); ++pattern)
                if (std::regex_search(it.key(), std::regex(pattern.key()))) {
                    matched = true;
                    checkSchema(it.value(), pattern.value(), definitions, propertyPointer(pointer, it.key()), errors, warnings);
                }
            if (!matched && schema.value("additionalProperties", true) == false) warnings.push_back({propertyPointer(pointer, it.key()), it.key()});
        }
    }
}
}
