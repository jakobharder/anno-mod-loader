#include "rda.h"
#include "filedb.h"
#include "nlohmann/json.hpp"
#include <zlib.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <codecvt>
#include <cstring>
#include <limits>
#include <locale>
#include <set>
#include <stdexcept>

namespace gamedata {
namespace {
constexpr uint64_t maxDirectory = 256ull * 1024 * 1024;
constexpr uint64_t maxContent = 4ull * 1024 * 1024 * 1024;
uint64_t number(const char* data, unsigned width) {
    uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i) value |= uint64_t(static_cast<unsigned char>(data[i])) << (8 * i);
    return value;
}
bool configArchive(const fs::path& path) {
    const auto name = key(path.filename().u8string());
    if (name == "config.rda") return true;
    const std::string prefix = "zz_patchfiles_", suffix = ".rda";
    if (name.rfind(prefix, 0) != 0 || name.size() <= prefix.size() + suffix.size()
        || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) return false;
    return std::all_of(name.begin() + prefix.size(), name.end() - suffix.size(),
        [](unsigned char c) { return c >= '0' && c <= '9'; });
}
bool naturalLess(const fs::path& a, const fs::path& b) {
    auto x = key(a.filename().u8string()), y = key(b.filename().u8string());
    size_t i = 0, j = 0;
    while (i < x.size() && j < y.size()) {
        if (std::isdigit(static_cast<unsigned char>(x[i])) && std::isdigit(static_cast<unsigned char>(y[j]))) {
            size_t ix = i, jy = j;
            while (i < x.size() && std::isdigit(static_cast<unsigned char>(x[i]))) ++i;
            while (j < y.size() && std::isdigit(static_cast<unsigned char>(y[j]))) ++j;
            auto nx = x.substr(ix, i - ix), ny = y.substr(jy, j - jy);
            auto zx = nx.find_first_not_of('0'), zy = ny.find_first_not_of('0');
            nx = zx == std::string::npos ? "0" : nx.substr(zx);
            ny = zy == std::string::npos ? "0" : ny.substr(zy);
            if (nx.size() != ny.size()) return nx.size() < ny.size();
            if (nx != ny) return nx < ny;
        } else if (x[i] != y[j]) return x[i] < y[j];
        else { ++i; ++j; }
    }
    return i == x.size() && j == y.size() ? x < y : i == x.size();
}
}
std::string key(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return path;
}
namespace {
unsigned char foldPath(unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }
}
size_t PathHash::operator()(std::string_view path) const noexcept {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : path) { hash ^= foldPath(c); hash *= 1099511628211ull; }
    return static_cast<size_t>(hash);
}
bool PathEqual::operator()(std::string_view a, std::string_view b) const noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) if (foldPath(a[i]) != foldPath(b[i])) return false;
    return true;
}
std::string safePath(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    if (path.empty() || path[0] == '/' || path.find(':') != std::string::npos || path.find('\0') != std::string::npos)
        throw std::runtime_error("Invalid game-relative path: " + path);
    for (size_t start = 0; start < path.size();) {
        const auto end = path.find('/', start);
        const auto size = (end == std::string::npos ? path.size() : end) - start;
        if (size == 2 && path[start] == '.' && path[start + 1] == '.') throw std::runtime_error("Invalid game-relative path: " + path);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return path;
}
std::vector<char> Archive::bytes(uint64_t offset, uint64_t count) {
    if (offset > length || count > length - offset || count > maxContent)
        throw std::runtime_error("RDA read outside archive: " + filename.u8string());
    std::vector<char> result(static_cast<size_t>(count));
    stream.clear(); stream.seekg(static_cast<std::streamoff>(offset));
    if (count && !stream.read(result.data(), static_cast<std::streamsize>(count))) throw std::runtime_error("Truncated RDA: " + filename.u8string());
    return result;
}
Archive::Archive(const fs::path& path) : filename(path), stream(path, std::ios::binary) {
    if (!stream) throw std::runtime_error("Cannot open RDA: " + path.u8string());
    length = fs::file_size(path);
    auto magic = bytes(0, 36);
    if (!std::memcmp(magic.data(), "Resource File V2.2", 18)) width = 8;
    else {
        const std::u16string expected = u"Resource File V2.0";
        for (size_t i = 0; i < expected.size(); ++i)
            if (number(magic.data() + i * 2, 2) != expected[i]) throw std::runtime_error("Unsupported RDA: " + path.u8string());
        width = 4;
    }
}
std::vector<char> Archive::decode(std::vector<char> data, uint64_t size, uint32_t flags) {
    if (size > maxContent) throw std::runtime_error("RDA content exceeds supported size");
    // Older patch archives can retain an empty compressed directory block.
    if (data.empty() && size == 0) return data;
    if (flags & 2) {
        uint32_t state = width == 4 ? 0xA2C2A : 0x71C71C71;
        for (size_t i = 0; i + 1 < data.size(); i += 2) {
            state = state * 214013u + 2531011u;
            auto word = number(data.data() + i, 2) ^ ((state >> 16) & 0x7fff);
            data[i] = char(word); data[i + 1] = char(word >> 8);
        }
    }
    if (flags & 1) {
        std::vector<char> unpacked(static_cast<size_t>(size ? size : 1));
        uLongf actual = static_cast<uLongf>(unpacked.size());
        if (uncompress(reinterpret_cast<Bytef*>(unpacked.data()), &actual,
            reinterpret_cast<const Bytef*>(data.data()), static_cast<uLong>(data.size())) != Z_OK || actual != size)
            throw std::runtime_error("Invalid compressed RDA data: " + filename.u8string());
        unpacked.resize(static_cast<size_t>(size));
        return unpacked;
    }
    if (data.size() != size) throw std::runtime_error("Invalid RDA data size: " + filename.u8string());
    return data;
}
const Directory& Archive::directory(bool fingerprint) {
    if (loaded && (!fingerprint || fingerprinted)) return entries;
    const bool loadEntries = !loaded;
    const auto digest = [&](const std::vector<char>& data) {
        if (!fingerprint) return;
        for (unsigned char byte : data) { directoryDigest ^= byte; directoryDigest *= 1099511628211ull; }
    };
    auto first = bytes(width == 4 ? 1044 : 784, width);
    digest(first);
    uint64_t offset = number(first.data(), width);
    std::set<uint64_t> visited;
    std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t> utf8;
    while (offset < length) {
        if (!visited.insert(offset).second) throw std::runtime_error("Cyclic RDA block chain");
        auto header = bytes(offset, 8 + width * 3);
        digest(header);
        auto flags = uint32_t(number(header.data(), 4)), count = uint32_t(number(header.data() + 4, 4));
        auto packed = number(header.data() + 8, width), size = number(header.data() + 8 + width, width);
        if (flags & ~15u) throw std::runtime_error("Unsupported RDA block flags");
        if (!(flags & 8)) {
            uint64_t trailer = (flags & 4) ? width * 2 : 0;
            if (size != uint64_t(count) * (520 + width * 5) || size > maxDirectory || packed > maxDirectory
                || trailer > offset || packed > offset - trailer) throw std::runtime_error("Invalid RDA directory size");
            auto directoryOffset = offset - trailer - packed;
            auto data = decode(bytes(directoryOffset, packed), size, flags);
            digest(data);
            size_t block = SIZE_MAX;
            if (flags & 4) {
                auto sizes = bytes(offset - trailer, trailer);
                digest(sizes);
                auto blockPacked = number(sizes.data(), width), blockSize = number(sizes.data() + width, width);
                if (blockPacked > directoryOffset || blockSize > maxContent) throw std::runtime_error("Invalid resident RDA block");
                if (loadEntries) { block = blocks.size(); blocks.push_back({directoryOffset - blockPacked, blockPacked, blockSize, flags}); }
            }
            if (loadEntries) entries.reserve(entries.size() + count);
            for (uint32_t i = 0; loadEntries && i < count; ++i) {
                const auto* item = data.data() + size_t(i) * (520 + width * 5);
                std::string name;
                bool ascii = true;
                for (size_t c = 0; c < 520; c += 2) {
                    auto ch = char16_t(number(item + c, 2)); if (!ch) break;
                    if (ch > 127) { ascii = false; break; }
                    name.push_back(static_cast<char>(ch));
                }
                if (!ascii) {
                    std::u16string wide;
                    for (size_t c = 0; c < 520; c += 2) {
                        auto ch = char16_t(number(item + c, 2)); if (!ch) break; wide.push_back(ch);
                    }
                    name = utf8.to_bytes(wide);
                }
                Entry entry;
                name = safePath(std::move(name));
                entry.offset = number(item + 520, width); entry.packed = number(item + 520 + width, width);
                entry.size = number(item + 520 + width * 2, width); entry.flags = flags; entry.block = block;
                auto [found, inserted] = entries.try_emplace(std::move(name), entry);
                if (!inserted) {
                    // The last directory record wins, including its spelling.
                    // No references are exposed until directory loading ends.
                    auto node = entries.extract(found);
                    node.key() = std::move(name); node.mapped() = entry;
                    entries.insert(std::move(node));
                }
            }
        }
        offset = number(header.data() + 8 + width * 2, width);
    }
    if (offset != length && offset != UINT32_MAX && offset != UINT64_MAX) throw std::runtime_error("RDA block points beyond archive");
    loaded = true;
    fingerprinted = fingerprinted || fingerprint;
    return entries;
}
std::string Archive::signature() {
    directory();
    return nlohmann::json::array({fs::file_size(filename), fs::last_write_time(filename).time_since_epoch().count(), directoryDigest}).dump();
}
std::vector<char> Archive::read(const Entry& entry) {
    if (entry.block == SIZE_MAX) return decode(bytes(entry.offset, entry.packed), entry.size, entry.flags);
    if (residentBlock != entry.block) {
        const auto& block = blocks.at(entry.block);
        resident = decode(bytes(block.offset, block.packed), block.size, block.flags); residentBlock = entry.block;
    }
    if (entry.offset > resident.size() || entry.size > resident.size() - entry.offset) throw std::runtime_error("File outside resident RDA block");
    return {resident.begin() + entry.offset, resident.begin() + entry.offset + entry.size};
}
uint64_t Archive::storageOffset(const Entry& entry) const {
    return entry.block == SIZE_MAX ? entry.offset : blocks.at(entry.block).offset;
}
Source::Source(const fs::path& path) : root(fs::absolute(path)) {
    if (fs::is_regular_file(root)) { archives.push_back(std::make_unique<Archive>(root)); return; }
    if (!fs::is_directory(root)) throw std::runtime_error("Source does not exist: " + root.u8string());
    if (fs::is_directory(root / "data/base/config/export") || fs::is_directory(root / "data/config/export/main/asset")) {
        extracted = true; return;
    }
    auto collect = [](const fs::path& folder) {
        std::vector<fs::path> result;
        if (fs::is_directory(folder)) for (const auto& item : fs::directory_iterator(folder))
            if (item.is_regular_file() && key(item.path().extension().u8string()) == ".rda"
                && key(item.path().filename().u8string()) != "checksums.rda"
                && key(item.path().filename().u8string()) != "addon_checksums.rda") result.push_back(item.path());
        return result;
    };
    auto files = collect(root);
    if (files.empty()) {
        files = collect(root / "maindata");
        auto addon = collect(root / "addondata");
        files.insert(files.end(), addon.begin(), addon.end());
    }
    if (files.empty() && (fs::is_directory(root / "data") || fs::is_directory(root / "addondata"))) { extracted = true; return; }
    if (files.empty()) throw std::runtime_error("No RDA archives or extracted data in " + root.u8string());
    // Recognized 117 archives own the config namespace. Arbitrary archive
    // selections without these names remain generic, even when more files are added.
    configNamespace = std::any_of(files.begin(), files.end(), configArchive);
    std::sort(files.begin(), files.end(), [](const fs::path& a, const fs::path& b) {
        const bool aAddon = key(a.parent_path().filename().u8string()) == "addondata";
        const bool bAddon = key(b.parent_path().filename().u8string()) == "addondata";
        return aAddon != bAddon ? !aAddon : naturalLess(a, b);
    });
    // A selected archive remains independent of its installation's database.
    // For folders, prefer the game's archive table to filename heuristics.
    auto databaseFolder = files.front().parent_path();
    for (const auto* name : {"file_h.db", "file.db"}) if (fs::is_regular_file(databaseFolder / name)) {
        databasePath = databaseFolder / name;
        auto policy = readFileDbPolicy(databasePath);
        deletedFiles = std::move(policy.deleted);
        std::map<std::string, size_t> ranks;
        for (size_t i = 0; i < policy.archives.size(); ++i) {
            auto reference = fs::u8path(key(policy.archives[i]));
            for (const auto& file : files) {
                auto relative = key(file.lexically_relative(databaseFolder).generic_u8string());
                auto installed = key(file.lexically_relative(databaseFolder.parent_path()).generic_u8string());
                if (reference.generic_u8string() == relative || reference.generic_u8string() == installed ||
                    reference.generic_u8string() == "maindata/" + relative)
                    ranks[key(file.generic_u8string())] = i;
            }
        }
        std::stable_sort(files.begin(), files.end(), [&](const fs::path& a, const fs::path& b) {
            auto rank = [&](const fs::path& path) {
                auto found = ranks.find(key(path.generic_u8string()));
                return found == ranks.end() ? policy.archives.size() : found->second;
            };
            return rank(a) < rank(b);
        });
        break;
    }
    for (const auto& file : files) archives.push_back(std::make_unique<Archive>(file));
}
bool Source::eligible(const Archive& archive, const std::string& normalizedPath) const {
    constexpr std::string_view prefix = "data/base/config/";
    return !configNamespace || !PathEqual{}(std::string_view(normalizedPath).substr(0, prefix.size()), prefix) || configArchive(archive.filename);
}
void Source::loadDiskFiles() {
    if (!diskFiles.empty()) return;
    for (const auto* folder : {"data", "addondata"}) if (fs::is_directory(root / folder))
        for (const auto& file : fs::recursive_directory_iterator(root / folder)) if (file.is_regular_file())
            diskFiles[key(file.path().lexically_relative(root).generic_u8string())] = file.path();
}
void Source::prepareReadIndex() {
    if (indexed || extracted) return;
    unreadArchives = archives.size(); indexed = true;
}
void Source::indexNextArchive() {
    const auto started = std::chrono::steady_clock::now();
    auto* archive = archives[unreadArchives - 1].get();
    const auto& directory = archive->directory(false);
    readIndex.reserve(readIndex.size() + directory.size());
    for (const auto& [name, entry] : directory) {
        if ((deletedFiles.empty() || !deletedFiles.count(key(name))) && eligible(*archive, name)) readIndex.try_emplace(name, Location{archive, &entry});
    }
    --unreadArchives;
    indexReadMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
}
namespace {
bool pathLess(std::string_view a, std::string_view b) {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
        [](unsigned char x, unsigned char y) { return foldPath(x) < foldPath(y); });
}
std::string browsePath(const std::string& path, bool normalize = false) {
    if (path.empty()) return {};
    // Validate before normalization so absolute paths and ".." remain forbidden.
    auto result = key(safePath(path));
    if (normalize) {
        result = fs::u8path(result).lexically_normal().generic_u8string();
    }
    while (!result.empty() && result.back() == '/') result.pop_back();
    if (normalize && result == ".") return {};
    for (size_t start = 0; start < result.size();) {
        auto end = result.find('/', start);
        if (end == start || result.substr(start, end - start) == ".")
            throw std::runtime_error("Invalid game-relative path: " + path);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return result;
}
}
void Source::prepareBrowseIndex() {
    prepareReadIndex();
    while (unreadArchives) indexNextArchive();
    if (browseIndex.size() == readIndex.size()) return;
    browseIndex.clear(); browseIndex.reserve(readIndex.size());
    for (const auto& item : readIndex) browseIndex.push_back(item.first);
    std::sort(browseIndex.begin(), browseIndex.end(), pathLess);
}
fs::path Source::diskPath(const std::string& path) {
    auto actual = root;
    // Resolve each component case-insensitively without scanning the whole tree.
    for (const auto& component : fs::u8path(browsePath(path, true))) {
        auto next = actual / component;
        if (!fs::exists(next) && fs::is_directory(actual)) {
            for (const auto& item : fs::directory_iterator(actual))
                if (PathEqual{}(item.path().filename().u8string(), component.u8string())) { next = item.path(); break; }
        }
        actual = next;
    }
    auto relative = fs::weakly_canonical(actual).lexically_relative(fs::canonical(root));
    if (relative.empty() || *relative.begin() == "..") throw std::runtime_error("Invalid game-relative path: " + path);
    return actual;
}
FileInfo Source::stat(const std::string& path) {
    const auto normalized = browsePath(path, extracted);
    if (normalized.empty()) return {"", true, 0};
    if (extracted) {
        const auto top = normalized.substr(0, normalized.find('/'));
        if (top != "data" && top != "addondata") throw std::runtime_error("Game data does not contain " + path);
        const auto actual = diskPath(normalized);
        if (fs::is_directory(actual)) return {actual.filename().u8string(), true, 0};
        if (fs::is_regular_file(actual)) return {actual.filename().u8string(), false, fs::file_size(actual)};
    } else {
        prepareBrowseIndex();
        const auto name = [](std::string_view path) { return std::string(path.substr(path.find_last_of('/') + 1)); };
        const auto found = readIndex.find(normalized);
        if (found != readIndex.end()) return {name(found->first), false, found->second.entry->size};
        const auto prefix = normalized + '/';
        const auto first = std::lower_bound(browseIndex.begin(), browseIndex.end(), prefix, pathLess);
        if (first != browseIndex.end() && first->size() >= prefix.size() && PathEqual{}(first->substr(0, prefix.size()), prefix))
            return {name(first->substr(0, normalized.size())), true, 0};
    }
    throw std::runtime_error("Game data does not contain " + path);
}
std::vector<FileInfo> Source::readDirectory(const std::string& path) {
    const auto info = stat(path);
    if (!info.directory) throw std::runtime_error("Not a directory: " + path);
    std::vector<FileInfo> result;
    const auto normalized = browsePath(path, extracted);
    if (extracted) {
        for (const auto& item : fs::directory_iterator(diskPath(normalized))) {
            if (normalized.empty() && key(item.path().filename().u8string()) != "data" && key(item.path().filename().u8string()) != "addondata") continue;
            if (item.is_symlink()) continue;
            if (item.is_directory() || item.is_regular_file()) result.push_back({item.path().filename().u8string(), item.is_directory(), item.is_directory() ? 0 : item.file_size()});
        }
    } else {
        prepareBrowseIndex();
        const auto prefix = normalized.empty() ? "" : normalized + '/';
        auto first = std::lower_bound(browseIndex.begin(), browseIndex.end(), prefix, pathLess);
        while (first != browseIndex.end() && first->size() >= prefix.size() && PathEqual{}(first->substr(0, prefix.size()), prefix)) {
            const auto tail = first->substr(prefix.size());
            const auto slash = tail.find('/');
            const auto name = std::string(tail.substr(0, slash));
            if (slash == std::string_view::npos) {
                result.push_back({name, false, readIndex.at(*first).entry->size}); ++first;
            } else {
                result.push_back({name, true, 0});
                // Skip this entire subtree with a binary search.
                auto after = prefix + name + '/'; after.back() = '0';
                first = std::lower_bound(first, browseIndex.end(), after, pathLess);
            }
        }
    }
    return result;
}
std::vector<char> Source::read(const std::string& path, bool optional, uint64_t maxSize) {
    indexReadMs = 0;
    auto normalized = key(safePath(path));
    if (deletedFiles.count(normalized)) {
        if (optional) return {};
        throw std::runtime_error("Game data marks deleted: " + path);
    }
    const auto readEntry = [&](Archive& archive, const Entry& entry) {
        if (entry.size > maxSize) throw std::runtime_error("File exceeds supported size");
        return archive.read(entry);
    };
    if (indexed) {
        auto found = readIndex.find(normalized);
        if (found != readIndex.end()) return readEntry(*found->second.archive, *found->second.entry);
        // Fill one shared namespace from highest to lowest priority. Hits stop
        // early; the first miss completes the index so every later miss is O(1).
        while (unreadArchives) {
            indexNextArchive();
            found = readIndex.find(normalized);
            if (found != readIndex.end()) return readEntry(*found->second.archive, *found->second.entry);
        }
        if (optional) return {};
        throw std::runtime_error("Game data does not contain " + path);
    }
    if (extracted) {
        const auto actual = diskPath(path);
        if (fs::is_regular_file(actual)) {
            auto size = fs::file_size(actual);
            if (size > maxContent || size > maxSize) throw std::runtime_error("File exceeds supported size");
            std::vector<char> data(static_cast<size_t>(size)); std::ifstream input(actual, std::ios::binary);
            if (!input || (size && !input.read(data.data(), static_cast<std::streamsize>(size)))) throw std::runtime_error("Cannot read " + actual.u8string());
            return data;
        }
    } else for (auto i = archives.rbegin(); i != archives.rend(); ++i) {
        if (!eligible(**i, normalized)) continue;
        const auto& files = (*i)->directory(); auto found = files.find(normalized);
        if (found != files.end()) return readEntry(**i, found->second);
    }
    if (optional) return {};
    throw std::runtime_error("Game data does not contain " + path);
}
void Source::trimReadCache(size_t budget) {
    for (auto i = archives.rbegin(); i != archives.rend(); ++i) {
        const auto size = (*i)->readCacheSize();
        if (size > budget) (*i)->clearReadCache();
        else budget -= size;
    }
}
std::vector<char> Source::read(const File& file) {
    if (file.reader && file.entry) return file.reader->read(*file.entry);
    return read(file.path);
}
std::vector<File> Source::list(const std::function<void(const fs::path&)>& onArchive) {
    std::map<std::string, File> files;
    if (extracted) {
        loadDiskFiles(); for (const auto& file : diskFiles)
            files[file.first] = {file.second.lexically_relative(root).generic_u8string(), file.second, fs::file_size(file.second)};
    } else for (const auto& archive : archives) {
        if (onArchive) onArchive(archive->filename);
        for (const auto& file : archive->directory()) {
            if ((deletedFiles.empty() || !deletedFiles.count(key(file.first))) && eligible(*archive, file.first))
                files[key(file.first)] = {file.first, archive->filename, file.second.size, archive.get(), &file.second, archive->storageOffset(file.second)};
        }
    }
    std::vector<File> result; for (auto& file : files) result.push_back(std::move(file.second)); return result;
}
std::vector<std::string> Source::deletions() {
    std::set<std::string> paths;
    for (const auto& [normalized, path] : deletedFiles) paths.insert(path);
    // An older extraction may have used a different spelling of the same path.
    if (!deletedFiles.empty()) for (const auto& archive : archives) for (const auto& [path, entry] : archive->directory())
        if (deletedFiles.count(key(path))) paths.insert(path);
    return {paths.begin(), paths.end()};
}
std::vector<fs::path> Source::inputs() {
    std::vector<fs::path> result;
    if (extracted) {
        loadDiskFiles();
        for (const auto& file : diskFiles) result.push_back(file.second);
    } else {
        for (const auto& archive : archives) result.push_back(archive->filename);
        if (!databasePath.empty()) result.push_back(databasePath);
    }
    return result;
}
std::string Source::archiveSignature(const fs::path& path) {
    for (const auto& archive : archives) if (archive->filename == path) return archive->signature();
    throw std::runtime_error("Unknown RDA archive: " + path.u8string());
}
std::string Source::signature(const std::vector<std::string>& required) {
    nlohmann::json files = nlohmann::json::array();
    auto add = [&](const fs::path& file) { files.push_back({file.u8string(), fs::file_size(file), fs::last_write_time(file).time_since_epoch().count()}); };
    if (extracted) {
        for (const auto& relative : required) {
            auto path = root / fs::u8path(relative);
            if (!fs::is_regular_file(path)) {
                loadDiskFiles(); auto found = diskFiles.find(key(relative));
                if (found != diskFiles.end()) path = found->second;
            }
            if (fs::is_regular_file(path)) add(path);
            else files.push_back({relative, "missing"});
        }
    } else {
        for (const auto& archive : archives) add(archive->filename);
        if (!databasePath.empty()) add(databasePath);
    }
    return files.dump();
}
}
