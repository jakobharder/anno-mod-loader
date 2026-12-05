#include "filedb.h"
#include "rda.h"
#include <algorithm>
#include <codecvt>
#include <locale>
#include <stdexcept>

namespace gamedata {
namespace {
// The modern FileDB framing used by both file.db (1800) and file_h.db (117).
// Read the tag dictionaries rather than assuming that their numeric IDs match.
class Reader {
public:
    explicit Reader(const fs::path& path) : length(fs::file_size(path)), input(path, std::ios::binary) {
        if (!input) fail("cannot open database");
    }
    [[noreturn]] void fail(const std::string& reason) const { throw std::runtime_error("Invalid FileDB: " + reason); }
    void seek(uint64_t offset) {
        if (offset > length) fail("offset outside database");
        if (offset >= position && offset - position < 65536) input.ignore(static_cast<std::streamsize>(offset - position));
        else input.seekg(static_cast<std::streamoff>(offset));
        position = offset;
        if (!input) fail("cannot seek database");
    }
    std::string bytes(uint64_t size) {
        if (size > length - position || size > 65536) fail("invalid attribute size");
        std::string result(static_cast<size_t>(size), '\0');
        if (size && !input.read(result.data(), static_cast<std::streamsize>(size))) fail("truncated database");
        position += size; return result;
    }
    uint64_t number(unsigned width = 4) {
        auto data = bytes(width); uint64_t result = 0;
        for (unsigned i = 0; i < width; ++i) result |= uint64_t(static_cast<unsigned char>(data[i])) << (8 * i);
        return result;
    }
    std::map<uint32_t, std::string> names(uint64_t start, uint64_t end, bool attributes) {
        seek(start);
        if (end < start || end - start < 4) fail("invalid tag table");
        auto count = number();
        if (count > 32768 || count * 3 > end - position) fail("invalid tag count");
        std::vector<uint32_t> ids;
        for (uint64_t i = 0; i < count; ++i) {
            auto id = static_cast<uint32_t>(number(2));
            if (!id || (id >= 32768) != attributes) fail("invalid tag ID");
            ids.push_back(id);
        }
        std::map<uint32_t, std::string> result;
        for (auto id : ids) {
            std::string name;
            while (true) {
                if (position >= end || name.size() > 255) fail("unterminated tag name");
                auto c = static_cast<char>(number(1)); if (!c) break; name += c;
            }
            if (!result.emplace(id, name).second) fail("duplicate tag ID");
        }
        return result;
    }
    std::string text(uint64_t size) {
        if (size % 2) fail("invalid UTF-16 attribute");
        auto data = bytes(size); std::u16string value;
        for (size_t i = 0; i < data.size(); i += 2)
            value += char16_t(static_cast<unsigned char>(data[i]) | (uint16_t(static_cast<unsigned char>(data[i + 1])) << 8));
        if (!value.empty() && !value.back()) value.pop_back();
        std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t> utf8;
        return safePath(utf8.to_bytes(value));
    }
    uint64_t position = 0, length;
private:
    std::ifstream input;
};
}
FileDbPolicy readFileDbPolicy(const fs::path& path) {
    try {
        Reader reader(path);
        if (reader.length < 16) reader.fail("missing footer");
        reader.seek(reader.length - 16);
        auto tagsOffset = reader.number(), attributesOffset = reader.number();
        if (reader.number() != 8 || reader.number() != 0xfffffffdu) reader.fail("unsupported footer");
        if (tagsOffset >= attributesOffset || attributesOffset >= reader.length - 16) reader.fail("invalid dictionary offsets");
        auto names = reader.names(tagsOffset, attributesOffset, false);
        names.merge(reader.names(attributesOffset, reader.length - 16, true));
        names[1] = "List"; names[32768] = "Key";
        struct Frame { std::string tag, path; uint64_t flags = 0, archive = 0; };
        std::vector<Frame> stack;
        FileDbPolicy policy;
        uint64_t maxArchive = 0; bool hasFiles = false, root = false;
        reader.seek(0);
        while (reader.position < tagsOffset) {
            if (tagsOffset - reader.position < 8) reader.fail("truncated node header");
            auto size = reader.number(), id = reader.number();
            if (size > tagsOffset - reader.position) reader.fail("node outside content");
            if (id == 0) {
                if (size) reader.fail("invalid terminator");
                if (stack.empty()) continue; // Optional end marker after the root.
                auto frame = std::move(stack.back()); stack.pop_back();
                if (!frame.path.empty()) {
                    hasFiles = true; maxArchive = std::max(maxArchive, frame.archive);
                    if (frame.path.find('|') == std::string::npos) {
                        auto normalized = key(frame.path);
                        if (frame.flags & 8) policy.deleted[normalized] = std::move(frame.path);
                        else policy.deleted.erase(normalized);
                    }
                }
            } else if (id < 32768) {
                if (!names.count(id) || stack.size() >= 256 || size) reader.fail("invalid structure");
                if (stack.empty()) {
                    if (root || names.at(id) != "ArchiveMap") reader.fail("expected ArchiveMap");
                    root = true;
                }
                stack.push_back({names.at(id), ""});
            } else {
                if (stack.empty() || !names.count(id)) reader.fail("unexpected attribute");
                const auto& tag = names.at(id);
                auto next = reader.position + ((size + 7) / 8) * 8;
                if (next > tagsOffset) reader.fail("attribute outside content");
                if (tag == "FileName") stack.back().path = reader.text(size);
                else if (tag == "Flags" || tag == "ArchiveFileIndex") {
                    if (size != 4) reader.fail("invalid integer attribute");
                    auto value = reader.number();
                    if (tag == "Flags") stack.back().flags = value;
                    else stack.back().archive = value;
                } else if (tag == "Key" && size > 1 && stack.size() >= 2 && stack[stack.size() - 2].tag == "ArchiveFiles") {
                    auto archive = reader.text(size);
                    if (key(fs::u8path(archive).extension().u8string()) != ".rda") reader.fail("invalid archive name");
                    policy.archives.push_back(std::move(archive));
                }
                reader.seek(next); // Skip file data and resident buffers without reading them.
            }
        }
        if (!root || !stack.empty() || policy.archives.empty() || (hasFiles && maxArchive >= policy.archives.size()))
            reader.fail("incomplete archive map");
        return policy;
    } catch (const std::exception& error) {
        throw std::runtime_error("Cannot read " + path.u8string() + ": " + error.what());
    }
}
}
