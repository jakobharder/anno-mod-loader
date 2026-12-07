#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace gamedata {
inline constexpr const char* extractionManifestName = ".annomod-extract";
struct ExtractedFile {
    std::string path, archive, signature;
};
// Paths sharing an archive and signature are stored together, then compressed.
class ExtractionManifest {
public:
    static ExtractionManifest load(const std::filesystem::path& path);
    std::vector<char> encode(bool complete = true) const;
    bool complete = false;
    std::map<std::string, ExtractedFile> files;
};
}
