#pragma once
#include "libs/annobuild/build.h"
#include "rda.h"
#include "pugixml.hpp"
#include <map>
#include <set>

namespace annocheck {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
struct Report {
    Json diagnostics = Json::array();
    size_t patches = 0, checked = 0;
    bool complete = true;
    size_t metadataLine(const fs::path& file, std::string pointer = "$");
    size_t lineAt(const fs::path& file, const std::string& text, ptrdiff_t offset);
    void add(const std::string& code, const std::string& severity, const fs::path& file,
             size_t line, const std::string& message, const std::string& details = "");
private:
    std::map<fs::path, std::vector<size_t>> lineBreaks;
    std::map<fs::path, std::map<std::string, size_t>> metadataOffsets;
};
struct Module {
    fs::path root, metadata;
    Json info;
    std::string game, id;
    std::vector<fs::path> files;
    bool valid = false, checked = false;
};
const Json& rules();
std::string lower(std::string value);
std::string creatorKey(std::string value);
void checkMetadata(Module& mod, Report& report, const std::string& game = "");
void reportMetadata(const Module& mod, const Report& metadata, Report& report);
annobuild::OutputValidator buildValidator(bool guidRanges);
void checkGuidRangeDeclarations(const Module& mod, const Json& registry, Report& report);
void checkPersonalGuids(const std::map<fs::path, std::string>& xml, Report& report);
std::string oneLine(const std::string& text);
void printDiagnostic(std::ostream& out, const Json& diagnostic);
struct SchemaIssue { std::string pointer, message; };
struct SchemaWarning { std::string pointer, property; };
void checkSchema(const Json& value, const Json& schema, const Json& definitions,
                 const std::string& pointer, std::vector<SchemaIssue>& errors, std::vector<SchemaWarning>& warnings);
void checkXml(Module& mod, const fs::path& file, pugi::xml_document& doc,
              const std::string& text, Report& report);
void checkCreatorName(const Module& mod, const std::map<fs::path, std::string>& xml, Report& report);
void checkGuids(const Module& mod, const std::map<fs::path, std::string>& xml,
                const Json& registry, Report& report);
Json bundledGuidRegistry(const std::string& game);
Json downloadGuidRegistry(const std::string& game);
}
