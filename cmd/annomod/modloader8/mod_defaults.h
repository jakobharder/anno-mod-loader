#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace modloader8_detail {

struct ModEnvironment {
    std::map<std::string, std::string> variables;
    std::map<std::filesystem::path, std::string> mod_ids;

    std::string ModID(const std::filesystem::path& root) const;
};

ModEnvironment ReadModDefaults(const std::filesystem::path& root,
                              const std::vector<std::filesystem::path>& dependencies,
                              const std::function<std::string(const std::filesystem::path&)>& read = {});

}
