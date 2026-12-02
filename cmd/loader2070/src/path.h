#pragma once
#include "loader2070/loader.h"

namespace anno2070 {
inline std::string normalize_game_path(const std::filesystem::path& path) {
    return loader2070::normalizeGamePath(path);
}
} // namespace anno2070
