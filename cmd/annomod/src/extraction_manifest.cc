#include "extraction_manifest.h"
#include "rda.h"
#include "nlohmann/json.hpp"
#include <zlib.h>
#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace gamedata {
namespace {
using json = nlohmann::json;
constexpr size_t maxManifest = 256ull * 1024 * 1024;
constexpr size_t headerSize = 9; // AMEX1 followed by little-endian uncompressed size.
}
ExtractionManifest ExtractionManifest::load(const std::filesystem::path& path) {
    ExtractionManifest result;
    if (!std::filesystem::is_regular_file(path)) return result;
    try {
        const auto size = std::filesystem::file_size(path);
        if (size < headerSize || size > maxManifest) return {};
        std::vector<unsigned char> packed(static_cast<size_t>(size));
        std::ifstream input(path, std::ios::binary);
        if (!input.read(reinterpret_cast<char*>(packed.data()), packed.size()) ||
            std::string(packed.begin(), packed.begin() + 5) != "AMEX1") return {};
        uint32_t length = 0;
        for (unsigned i = 0; i < 4; ++i) length |= uint32_t(packed[5 + i]) << (8 * i);
        if (!length || length > maxManifest) return {};
        std::vector<char> bytes(length);
        uLongf actual = length;
        if (uncompress(reinterpret_cast<Bytef*>(bytes.data()), &actual, packed.data() + headerSize, packed.size() - headerSize) != Z_OK || actual != length) return {};
        const auto data = json::from_cbor(bytes);
        if (!data.is_array() || data.size() != 3 || data.at(0) != 1 || !data.at(1).is_boolean() || !data.at(2).is_array()) return {};
        result.complete = data.at(1).get<bool>();
        for (const auto& group : data.at(2)) {
            if (!group.is_array() || group.size() != 3 || !group.at(2).is_array()) return {};
            const auto archive = safePath(group.at(0).get<std::string>());
            const auto signature = group.at(1).get<std::string>();
            for (const auto& value : group.at(2)) {
                auto name = safePath(value.get<std::string>());
                if (key(name) == extractionManifestName || key(name) == std::string(extractionManifestName) + ".tmp") return {};
                if (!result.files.emplace(key(name), ExtractedFile{name, archive, signature}).second) return {};
            }
        }
    } catch (const std::exception&) {
        // Missing, old or corrupt state is a cache miss, never a reason to skip files.
        return {};
    }
    // A filtered retry may complete without visiting every path from the failed run.
    // Keep ownership, but never let that retry revalidate the unvisited signatures.
    if (!result.complete) for (auto& [path, file] : result.files) file.signature.clear();
    return result;
}
std::vector<char> ExtractionManifest::encode(bool complete) const {
    std::map<std::pair<std::string, std::string>, std::vector<std::string>> groups;
    for (const auto& [path, file] : files) groups[{file.archive, file.signature}].push_back(file.path);
    json entries = json::array();
    for (const auto& [source, paths] : groups) entries.push_back(json::array({source.first, source.second, paths}));
    const auto bytes = json::to_cbor(json::array({1, complete, entries}));
    if (bytes.size() > maxManifest) throw std::runtime_error("Extraction manifest is too large");
    uLongf size = compressBound(bytes.size());
    std::vector<char> packed(headerSize + size);
    std::copy_n("AMEX1", 5, packed.begin());
    for (unsigned i = 0; i < 4; ++i) packed[5 + i] = char((bytes.size() >> (8 * i)) & 255);
    if (compress2(reinterpret_cast<Bytef*>(packed.data() + headerSize), &size, bytes.data(), bytes.size(), Z_BEST_COMPRESSION) != Z_OK)
        throw std::runtime_error("Cannot compress extraction manifest");
    packed.resize(headerSize + size);
    if (packed.size() > maxManifest) throw std::runtime_error("Extraction manifest is too large");
    return packed;
}
}
