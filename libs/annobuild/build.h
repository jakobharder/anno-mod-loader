#pragma once

#include <filesystem>
#include <functional>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// Tooling only. No parser types cross the frozen game-engine interface.
namespace annobuild {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;

std::string readFile(const fs::path& path);
void writeFile(const fs::path& path, const std::string& data);
Json readJson(const fs::path& path, const Json::parser_callback_t& callback = {}); // JSONC, including trailing commas.
std::string base64(const std::string& data);
std::string runProcess(const fs::path& executable, const std::vector<std::string>& arguments,
                       const fs::path& workingDirectory = {});

struct Context {
    fs::path source, output, cache, annoRda;
    std::function<void(const fs::path&)> depend;
    std::function<fs::path(const std::string&)> tool;
    std::function<void(const std::string&)> log;
};

void convertCfgYaml(Context& context, const std::vector<fs::path>& files, const Json& options);
void convertRdp(Context& context, const std::vector<fs::path>& files, const Json& options);
void convertGltf(Context& context, const std::vector<fs::path>& files, const Json& options);
void convertTexture(Context& context, const std::vector<fs::path>& files, const Json& options);

bool matchesGlob(const std::string& path, const std::string& pattern);
std::vector<fs::path> selectFiles(const fs::path& root, const std::string& pattern);

using OutputValidator = std::function<void(const fs::path&, const std::vector<fs::path>&)>;

struct Request {
    std::vector<std::string> inputs;
    fs::path output = "out", annoRda, rdm4, annotex, cancelFile;
    std::string packageTemplate;
    // Tooling validation runs on staged output and on reused cached output before publication.
    OutputValidator validate;
    bool force = false, refreshAssets = false, allowEmpty = false, listInputs = false;
};
void build(const Request& request);
}
