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
    void add(const std::string& code, const std::string& severity, const fs::path& file,
             size_t line, const std::string& message);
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
size_t lineAt(const std::string& text, ptrdiff_t offset);
void checkSchema(const Json& value, const Json& schema, const Json& definitions,
                 const std::string& pointer, std::vector<std::string>& errors);
void checkXml(Module& mod, const fs::path& file, pugi::xml_document& doc,
              const std::string& text, Report& report);
void checkGuids(const Module& mod, const std::map<fs::path, std::string>& xml,
                const std::set<long long>& vanilla, bool hasBaseline, const Json& registry, Report& report);
Json downloadGuidRegistry(const std::string& game);
}
