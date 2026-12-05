#include "check.h"
#include <algorithm>
#include <climits>
#include <chrono>
#include <sstream>
#include <regex>
#include <locale>

namespace annocheck {
std::string creatorKey(std::string text) {
    static const std::regex annotations{R"(\([^()]*\)|\[[^\[\]]*\]|\{[^{}]*\}|<[^<>]*>)"};
    for (;;) {
        auto stripped = std::regex_replace(text, annotations, "");
        if (stripped == text) break;
        text = std::move(stripped);
    }
    static const auto locale = [] { try { return std::locale(""); } catch (...) { return std::locale::classic(); } }();
    const auto& characters = std::use_facet<std::ctype<wchar_t>>(locale);
    std::wstring result;
    for (auto c : pugi::as_wide(text)) if (characters.is(std::ctype_base::alnum, c)) result += characters.tolower(c);
    return pugi::as_utf8(result);
}
namespace {
bool number(const std::string& text, long long& value) {
    if (!std::regex_match(text, std::regex(R"(-?[0-9]+)"))) return false;
    try { value = std::stoll(text); return true; } catch (...) { return false; }
}
struct Range { long long start, end; std::string name; bool special; };
}
Json downloadGuidRegistry(const std::string& game) {
    const auto url = "https://raw.githubusercontent.com/anno-mods/GuidRanges/main/" + game + "/guids.md";
    const auto text = annobuild::runProcess("curl", {"--disable", "--fail", "--silent", "--show-error", "--location",
        "--proto", "=https", "--proto-redir", "=https", "--connect-timeout", "10", "--max-time", "30",
        "--max-filesize", "1048576", "--", url});
    const auto numeric = [](std::string value) {
        value.erase(std::remove(value.begin(), value.end(), '.'), value.end());
        long long result;
        if (!number(value, result)) throw std::runtime_error("Invalid GUID registry number: " + value);
        return result;
    };
    std::smatch safe;
    if (!std::regex_search(text, safe, std::regex(R"(\*\*([0-9.]+) - ([0-9.]+)\*\*)")))
        throw std::runtime_error("GUID registry has no safe interval: " + url);
    Json data{{"safe", {{"start", numeric(safe[1])}, {"end", numeric(safe[2])}}}, {"ranges", Json::array()}};
    if (data["safe"]["start"].get<long long>() > data["safe"]["end"].get<long long>())
        throw std::runtime_error("Invalid safe GUID interval: " + url);
    std::istringstream lines(text);
    std::string line;
    const std::regex row(R"(^\s*\|\s*([^|]+?)\s*\|\s*(-?[0-9.]+)\s*\|\s*(-?[0-9.]+)\s*\|\s*$)");
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::smatch match;
        if (!std::regex_match(line, match, row)) {
            // Headers, separators and open-ended range markers are not reservations.
            if (line.find('|') != std::string::npos && line.find("User") == std::string::npos &&
                line.find("---") == std::string::npos && line.find("range start") == std::string::npos && line.find("range end") == std::string::npos)
                throw std::runtime_error("Unrecognized GUID registry row: " + line);
            continue;
        }
        const auto start = numeric(match[2]), end = numeric(match[3]);
        if (start > end) throw std::runtime_error("Invalid GUID registry interval: " + line);
        auto name = match[1].str();
        const auto last = name.find_last_not_of(" \t");
        name.erase(last + 1);
        data["ranges"].push_back({{"name", name}, {"start", start}, {"end", end}});
    }
    if (data["ranges"].empty()) throw std::runtime_error("GUID registry has no reservations: " + url);
    // Include the actual downloaded policy, so results remain reproducible as the registry changes.
    data["provenance"] = {{"source", url}, {"retrievedAt", std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count()}, {"snapshot", data}};
    return data;
}
void checkGuids(const Module& mod, const std::map<fs::path, std::string>& xml,
                const std::set<long long>& vanilla, bool hasBaseline, const Json& data, Report& report) {
    std::vector<Range> registry, allowed;
    for (const auto& entry : data["ranges"]) {
        auto name = entry["name"].get<std::string>();
        const auto key = creatorKey(name);
        registry.push_back({entry["start"], entry["end"], name,
            key == "personaluse" || key.find("reserved") != std::string::npos || key == "mapeditorexports"});
    }
    bool declarationsValid = mod.valid;
    auto authorize = [&](const std::string& name, long long start, long long end, bool explicitRange) {
        auto key = creatorKey(name);
        std::vector<Range> matches;
        for (const auto& range : registry) if (!range.special && !key.empty() && creatorKey(range.name) == key && range.end >= start && range.start <= end)
            matches.push_back({std::max(start, range.start), std::min(end, range.end), range.name, false});
        std::sort(matches.begin(), matches.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
        auto next = start;
        for (const auto& range : matches) if (range.start <= next) next = std::max(next, range.end == LLONG_MAX ? LLONG_MAX : range.end + 1);
        if (matches.empty() || (explicitRange && next <= end)) {
            declarationsValid = false;
            report.add("guid-declaration", "error", mod.metadata, 1, "GuidRanges reservation is unknown or does not own the complete interval: " + name + ".");
            return;
        }
        allowed.insert(allowed.end(), matches.begin(), matches.end());
    };
    std::string creator;
    if (mod.info.contains("CreatorName") && mod.info["CreatorName"].is_string()) creator = mod.info["CreatorName"];
    // CreatorName implicitly authorizes all registered ranges bearing that name.
    for (const auto& range : registry) if (!range.special && !creatorKey(creator).empty() && creatorKey(range.name) == creatorKey(creator)) allowed.push_back(range);
    if (mod.info.contains("GuidRanges") && mod.info["GuidRanges"].is_array()) for (const auto& declaration : mod.info["GuidRanges"]) {
        if (declaration.is_string()) authorize(declaration, LLONG_MIN, LLONG_MAX - 1, false);
        else if (declaration.is_object()) for (auto item = declaration.begin(); item != declaration.end(); ++item) {
            if (!item.value().is_string()) continue;
            const auto dash = item.key().find('-', 1);
            long long start, end;
            if (!number(item.key().substr(0, dash), start) ||
                !number(dash == std::string::npos ? item.key() : item.key().substr(dash + 1), end) || start > end || end == LLONG_MAX) {
                declarationsValid = false;
                report.add("guid-declaration", "error", mod.metadata, 1, "GuidRanges interval must contain ordered integer GUIDs: " + item.key());
                continue;
            }
            authorize(item.value(), start, end, true);
        }
    }
    bool needsCreator = false, hasDefinitions = false;
    for (const auto& [file, text] : xml) {
        pugi::xml_document doc;
        if (!doc.load_buffer(text.data(), text.size(), pugi::parse_default | pugi::parse_fragment)) continue;
        for (auto selected : doc.select_nodes("//Asset/Values/Standard/GUID")) {
            hasDefinitions = true;
            const auto node = selected.node();
            auto value = std::string{node.child_value()};
            const auto first = value.find_first_not_of(" \t\r\n"), last = value.find_last_not_of(" \t\r\n");
            value = first == std::string::npos ? "" : value.substr(first, last - first + 1);
            const auto line = lineAt(text, node.offset_debug());
            long long guid;
            if (!number(value, guid)) {
                if (std::regex_match(value, std::regex(R"(-?[0-9]+)")))
                    report.add("guid-invalid", "error", file, line, "Asset GUID has no representable registered reservation: " + value);
                else {
                    report.complete = false;
                    report.add("guid-unresolved", "info", file, line, "Cannot statically assess asset GUID: " + value);
                }
                continue;
            }
            if (hasBaseline && vanilla.contains(guid)) continue;
            if (hasBaseline) needsCreator = true;
            if (guid >= 2001000000 && guid <= 2001009999) {
                report.add("guid-personal", "error", file, line, "Do not publish personal-use GUID " + std::to_string(guid) + ".");
                continue;
            }
            if (!hasBaseline) continue; // Vanilla overrides need a baseline before classification.
            std::vector<Range> matches;
            for (const auto& range : registry) if (range.start <= guid && guid <= range.end) matches.push_back(range);
            if (matches.empty() && (guid < data["safe"]["start"].get<long long>() || guid > data["safe"]["end"].get<long long>())) {
                report.add("guid-invalid", "error", file, line, "Asset GUID " + std::to_string(guid) + " is outside the safe interval and has no registered reservation.");
                continue;
            }
            needsCreator = true;
            if (matches.empty()) report.add("guid-unregistered", "error", file, line, "Asset GUID " + std::to_string(guid) + " is unregistered; register it at github.com/anno-mods/GuidRanges.");
            else {
                std::set<std::string> owners;
                bool special = false, authorized = false;
                for (const auto& range : matches) { owners.insert(creatorKey(range.name)); special |= range.special; }
                for (const auto& range : allowed) authorized |= range.start <= guid && guid <= range.end;
                if (special || owners.size() > 1) report.complete = false;
                if (special) report.add("guid-reserved", "info", file, line, "GUID " + std::to_string(guid) + " belongs to a special-purpose reservation; ownership needs review.");
                else if (owners.size() > 1) report.add("guid-ambiguous", "info", file, line, "GUID " + std::to_string(guid) + " has overlapping registry owners.");
                if (!special && owners.size() == 1 && !authorized && declarationsValid && !creatorKey(creator).empty()) report.add("guid-ownership", "error", file, line, "GUID " + std::to_string(guid) + " is outside CreatorName and declared GuidRanges reservations.");
            }
        }
    }
    if (mod.valid && needsCreator && creatorKey(creator).empty()) report.add("creator-missing", "error", mod.metadata, 1, "CreatorName is required when the mod defines new asset GUIDs.");
    if (!hasBaseline && hasDefinitions) {
        report.complete = false;
        report.add("guid-skipped", "info", mod.metadata, 1, "New-GUID ownership checks need the game's baseline assets via --rda.");
    }
}
}
