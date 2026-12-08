#pragma once
// Format reference: RDAExplorer's RDAReader, FileHeader, DirEntry and
// RDAMemoryResidentHelper (https://github.com/lysanntranvouez/RDAExplorer).
// Only directory tables and requested payload blocks are read.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gamedata {
namespace fs = std::filesystem;
struct Entry {
    uint64_t offset = 0, packed = 0, size = 0;
    uint32_t flags = 0;
    size_t block = SIZE_MAX;
};
struct PathHash {
    size_t operator()(std::string_view path) const noexcept;
};
struct PathEqual {
    bool operator()(std::string_view a, std::string_view b) const noexcept;
};
using Directory = std::unordered_map<std::string, Entry, PathHash, PathEqual>;
class Archive {
public:
    explicit Archive(const fs::path& filename);
    const Directory& directory(bool fingerprint = true);
    std::vector<char> read(const Entry& entry);
    uint64_t storageOffset(const Entry& entry) const;
    std::string signature();
    size_t readCacheSize() const { return resident.size(); }
    void clearReadCache() { std::vector<char>().swap(resident); residentBlock = SIZE_MAX; }
    fs::path filename;
private:
    struct Block { uint64_t offset, packed, size; uint32_t flags; };
    std::ifstream stream;
    uint64_t length;
    unsigned width;
    bool loaded = false;
    bool fingerprinted = false;
    uint64_t directoryDigest = 14695981039346656037ull;
    Directory entries;
    std::vector<Block> blocks;
    size_t residentBlock = SIZE_MAX;
    std::vector<char> resident;
    std::vector<char> bytes(uint64_t offset, uint64_t count);
    std::vector<char> decode(std::vector<char> data, uint64_t size, uint32_t flags);
};
std::string key(std::string path);
std::string safePath(std::string path);
struct File {
    std::string path;
    fs::path archive;
    uint64_t size;
    // Archive directory entries remain valid for the lifetime of their Source.
    Archive* reader = nullptr;
    const Entry* entry = nullptr;
    uint64_t storageOffset = 0;
};
struct FileInfo {
    std::string name;
    bool directory = false;
    uint64_t size = 0;
};
class Source {
public:
    explicit Source(const fs::path& path);
    std::vector<char> read(const std::string& path, bool optional = false, uint64_t maxSize = UINT64_MAX);
    std::vector<char> read(const File& file);
    std::vector<File> list(const std::function<void(const fs::path&)>& onArchive = {});
    std::vector<std::string> deletions();
    void trimReadCache(size_t budget);
    // Keep an effective path -> archive/entry hash index for repeated reads.
    // Filled lazily in patch priority order; a first miss completes the index.
    void prepareReadIndex();
    FileInfo stat(const std::string& path);
    std::vector<FileInfo> readDirectory(const std::string& path);
    double lastIndexReadMs() const { return indexReadMs; }
    bool isExtracted() const { return extracted; }
    std::vector<fs::path> inputs();
    std::string archiveSignature(const fs::path& archive);
    std::string signature(const std::vector<std::string>& paths);
private:
    fs::path root;
    bool extracted = false;
    bool configNamespace = false;
    fs::path databasePath;
    std::map<std::string, std::string> deletedFiles;
    bool eligible(const Archive& archive, const std::string& normalizedPath) const;
    std::vector<std::unique_ptr<Archive>> archives;
    std::map<std::string, fs::path> diskFiles;
    void loadDiskFiles();
    struct Location { Archive* archive; const Entry* entry; };
    // Views point into immutable Archive directory keys owned by this Source.
    std::unordered_map<std::string_view, Location, PathHash, PathEqual> readIndex;
    bool indexed = false;
    size_t unreadArchives = 0;
    double indexReadMs = 0;
    void indexNextArchive();
    void prepareBrowseIndex();
    // Sorted views reuse the archive-owned paths; no second set of path strings.
    std::vector<std::string_view> browseIndex;
    fs::path diskPath(const std::string& path);
};
}
