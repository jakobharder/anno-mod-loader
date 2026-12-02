#pragma once
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <string>
#include <vector>

namespace modloader {
enum class Action { Patch, Diff, Show };
struct Request {
    Action command = Action::Patch;
    bool verbose = false;
    bool skipOutput = false;
    std::filesystem::path targetPath; // Logical member path, used for format detection.
    std::function<std::vector<char>()> readTarget; // Optional tooling-owned source; no archive dependency in either engine.
    std::filesystem::path patchPath;
    std::filesystem::path outputFile; // Serialization format hint; the caller owns the output stream.
    std::vector<std::filesystem::path> modPaths;
    std::vector<std::filesystem::path> prepatchPaths;
    bool useStdin = false;
    std::filesystem::path stdinPath;
};
struct Engine {
    const char* game;
    const char* loaderVersion;
    const char* parserVersion;
    int (*execute)(const Request&, const std::string& patchContent, std::ostream&);
};
const Engine& modloader7();
const Engine& modloader8();
const Engine& modloader2070();
}
