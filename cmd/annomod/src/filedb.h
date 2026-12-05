#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace gamedata {
struct FileDbPolicy {
    std::vector<std::string> archives;
    // Case-insensitive lookup, preserving the path spelling for extraction cleanup.
    std::map<std::string, std::string> deleted;
};
FileDbPolicy readFileDbPolicy(const std::filesystem::path& path);
}
