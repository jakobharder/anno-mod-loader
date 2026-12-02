#include "mod_folder_check.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <system_error>

#include "xml_operations_log.h"

namespace xmlops8 {
namespace {

// Folder names that every second mod picks, so two mods overwrite each other's files.
constexpr std::array<std::string_view, 1> kCollisionProneFolders = { "modgraphics" };

bool EqualsIgnoreCase(const std::string& a, std::string_view b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
        [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

int CheckFolder(const std::filesystem::path& parent, std::string_view parent_label, std::string_view mod_id)
{
    namespace fs = std::filesystem;
    std::error_code error;
    int warnings = 0;
    for (fs::directory_iterator it(parent, error), end; !error && it != end; it.increment(error)) {
        std::error_code status_error;
        if (!it->is_directory(status_error)) {
            continue;
        }
        const std::string name = it->path().filename().string();
        for (const auto folder : kCollisionProneFolders) {
            if (EqualsIgnoreCase(name, folder)) {
                LogWarn(LogContext{ LogType::Quality, mod_id },
                    "The folder \"{}{}/\" is prone to collisions with other mods. Use a more unique name, e.g. \"{}<your-mod-id>-graphics/\".",
                    parent_label, name, parent_label);
                ++warnings;
            }
        }
    }
    return warnings;
}

} // namespace

int CheckModFolderNames(const std::filesystem::path& mod_path, std::string_view mod_id)
{
    // Separate statements: the order of the log lines must not depend on operand evaluation order.
    int warnings = CheckFolder(mod_path, "", mod_id);
    warnings += CheckFolder(mod_path / "data", "data/", mod_id);

    // The usual place is one level deeper: data/<mod name>/modgraphics/
    std::error_code error;
    for (std::filesystem::directory_iterator it(mod_path / "data", error), end; !error && it != end; it.increment(error)) {
        std::error_code status_error;
        if (it->is_directory(status_error)) {
            warnings += CheckFolder(it->path(), "data/" + it->path().filename().string() + "/", mod_id);
        }
    }
    return warnings;
}

} // namespace xmlops8
