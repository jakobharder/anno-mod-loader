#pragma once
#include "build.h"
#include <set>

namespace annobuild {
// Cancellation is cooperative until publication starts; its commit must finish.
class CancellationScope {
    fs::path previous;
public:
    explicit CancellationScope(const fs::path& marker);
    ~CancellationScope();
    CancellationScope(const CancellationScope&) = delete;
    CancellationScope& operator=(const CancellationScope&) = delete;
};
void checkCancelled();
// Normalize generated XML text before encoding any binary payloads.
std::string xmlCrlf(const std::string& text);
fs::path executableDirectory();
fs::path executablePath();
fs::path resolveTool(const std::string& name, const fs::path& overridePath);
std::string fingerprint(const fs::path& path, const std::set<fs::path>& excluded = {});
std::string fingerprintText(const std::string& data);
bool contained(const fs::path& path, const fs::path& root);
void extractZip(const fs::path& archive, const fs::path& output);
// Write only the supplied mod-relative files beneath one archive folder.
// Uses classic ZIP (raw Deflate), publishing atomically after validation.
void writeZip(const fs::path& root, const std::vector<fs::path>& files,
              const std::string& prefix, const fs::path& output);
// Probe archive basenames on the destination filesystem to detect Unicode
// case/normalization aliases without modifying any actual archive.
void assertDistinctZipNames(const fs::path& outputRoot,
                            const std::vector<fs::path>& archiveDestinations);
}
