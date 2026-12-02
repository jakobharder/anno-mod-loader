#pragma once

#include <filesystem>
#include <string_view>

namespace xmlops8 {

/// Warns (LogType::Quality) about folder names in a mod that are prone to collisions with other mods,
/// e.g. a generic `modgraphics/` folder. Looks at the mod root and `data/` only.
/// Returns the number of warnings.
int CheckModFolderNames(const std::filesystem::path& mod_path, std::string_view mod_id);

} // namespace xmlops8
