#include "internal.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <limits>
#include <random>
#include <set>
#include <stdexcept>
#include <system_error>
#include <zlib.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace annobuild {
namespace {
constexpr uint64_t limit32 = 0xffffffffull; // ZIP64 sentinel is deliberately excluded.
constexpr uint16_t utf8 = 0x0800;
constexpr uint16_t date1980 = 0x0021; // 1980-01-01, independent of host clock/timezone.

[[noreturn]] void invalid(const std::string& reason) { throw std::runtime_error("Cannot create ZIP: " + reason); }
void validUtf8(const std::string& name) {
    for (size_t i = 0; i < name.size();) {
        const auto first = static_cast<unsigned char>(name[i++]);
        if (first < 0x80) continue;
        unsigned remaining;
        uint32_t value, minimum;
        if (first >= 0xc2 && first <= 0xdf) { remaining = 1; value = first & 0x1f; minimum = 0x80; }
        else if (first >= 0xe0 && first <= 0xef) { remaining = 2; value = first & 0x0f; minimum = 0x800; }
        else if (first >= 0xf0 && first <= 0xf4) { remaining = 3; value = first & 0x07; minimum = 0x10000; }
        else invalid("filename is not UTF-8");
        if (remaining > name.size() - i) invalid("filename is not UTF-8");
        for (unsigned n = 0; n < remaining; ++n) {
            const auto next = static_cast<unsigned char>(name[i++]);
            if ((next & 0xc0) != 0x80) invalid("filename is not UTF-8");
            value = (value << 6) | (next & 0x3f);
        }
        if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) invalid("filename is not UTF-8");
    }
}
void safeRelative(const fs::path& relative) {
    const auto name = relative.generic_u8string();
    if (name.empty() || relative.is_absolute() || relative.has_root_name() || name.find_first_of("\\:") != std::string::npos || name.find('\0') != std::string::npos)
        invalid("unsafe entry path: " + name);
    for (const auto& part : relative) if (part.empty() || part == "." || part == "..") invalid("unsafe entry path: " + name);
    validUtf8(name);
}
void safeInput(const fs::path& root, const fs::path& relative) {
    auto path = root;
    for (const auto& part : relative) {
        path /= part;
        if (fs::is_symlink(fs::symlink_status(path))) invalid("symlink input: " + path.u8string());
    }
    if (!fs::is_regular_file(path)) invalid("input is not a regular file: " + path.u8string());
}
void u16(std::ostream& stream, uint16_t value) {
    const char bytes[] = {static_cast<char>(value), static_cast<char>(value >> 8)};
    stream.write(bytes, sizeof(bytes));
}
void u32(std::ostream& stream, uint32_t value) {
    const char bytes[] = {static_cast<char>(value), static_cast<char>(value >> 8), static_cast<char>(value >> 16), static_cast<char>(value >> 24)};
    stream.write(bytes, sizeof(bytes));
}
uint32_t position(std::fstream& stream) {
    const auto offset = stream.tellp();
    if (offset < 0) invalid("failed to write archive");
    if (static_cast<uint64_t>(offset) >= limit32) invalid("archive exceeds classic ZIP size limit (ZIP64 is not supported)");
    return static_cast<uint32_t>(offset);
}
struct Entry {
    fs::path relative;
    std::string name;
    uint32_t plain = 0, compressed = 0, crc = 0, offset = 0;
};
class Deflate {
public:
    z_stream stream{};
    Deflate() {
        if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
            invalid("cannot initialize Deflate compression");
    }
    ~Deflate() { deflateEnd(&stream); }
    Deflate(const Deflate&) = delete;
    Deflate& operator=(const Deflate&) = delete;
};
class Staging {
public:
    fs::path directory;
    explicit Staging(const fs::path& parent) {
        std::random_device random;
        for (unsigned attempt = 0; attempt < 32; ++attempt) {
            checkCancelled();
            auto candidate = parent / (".annomod-zip-" + std::to_string(random()) + "-" + std::to_string(random()));
            std::error_code error;
            if (fs::create_directory(candidate, error)) { directory = candidate; return; }
            if (error) throw fs::filesystem_error("Cannot create ZIP staging directory", candidate, error);
        }
        invalid("cannot allocate staging directory");
    }
    ~Staging() { std::error_code ignored; fs::remove_all(directory, ignored); }
    Staging(const Staging&) = delete;
    Staging& operator=(const Staging&) = delete;
};
void localHeader(std::fstream& stream, Entry& entry) {
    entry.offset = position(stream);
    u32(stream, 0x04034b50); u16(stream, 20); u16(stream, utf8); u16(stream, 8);
    u16(stream, 0); u16(stream, date1980);
    u32(stream, 0); u32(stream, 0); u32(stream, 0);
    u16(stream, static_cast<uint16_t>(entry.name.size())); u16(stream, 0);
    stream.write(entry.name.data(), static_cast<std::streamsize>(entry.name.size()));
}
void compress(std::fstream& archive, const fs::path& root, Entry& entry) {
    checkCancelled();
    safeInput(root, entry.relative);
    std::ifstream source(root / entry.relative, std::ios::binary);
    if (!source) invalid("cannot read " + (root / entry.relative).u8string());
    localHeader(archive, entry);
    Deflate deflate;
    std::array<unsigned char, 65536> input{}, output{};
    uint64_t plain = 0, compressed = 0;
    auto crc = crc32(0, Z_NULL, 0);
    for (;;) {
        checkCancelled();
        source.read(reinterpret_cast<char*>(input.data()), static_cast<std::streamsize>(input.size()));
        const auto count = source.gcount();
        if (source.bad() || (source.fail() && !source.eof())) invalid("failed to read " + (root / entry.relative).u8string());
        plain += static_cast<uint64_t>(count);
        if (plain >= limit32) invalid("input exceeds classic ZIP size limit: " + entry.name);
        crc = crc32(crc, input.data(), static_cast<uInt>(count));
        const int flush = source.eof() ? Z_FINISH : Z_NO_FLUSH;
        deflate.stream.next_in = input.data();
        deflate.stream.avail_in = static_cast<uInt>(count);
        int result;
        do {
            checkCancelled();
            deflate.stream.next_out = output.data();
            deflate.stream.avail_out = static_cast<uInt>(output.size());
            result = ::deflate(&deflate.stream, flush);
            // A full output buffer can require one last no-input probe. zlib
            // reports Z_BUF_ERROR when that probe has nothing left to emit.
            if (result == Z_BUF_ERROR && flush == Z_NO_FLUSH && !deflate.stream.avail_in) break;
            if (result != Z_OK && result != Z_STREAM_END) invalid("Deflate compression failed: " + entry.name);
            const auto size = output.size() - deflate.stream.avail_out;
            compressed += size;
            if (compressed >= limit32) invalid("compressed input exceeds classic ZIP size limit: " + entry.name);
            archive.write(reinterpret_cast<const char*>(output.data()), static_cast<std::streamsize>(size));
            position(archive);
        } while (deflate.stream.avail_in || deflate.stream.avail_out == 0 || (flush == Z_FINISH && result != Z_STREAM_END));
        if (flush == Z_FINISH) break;
    }
    if (plain != entry.plain || fs::file_size(root / entry.relative) != plain) invalid("input changed while creating ZIP: " + entry.name);
    entry.compressed = static_cast<uint32_t>(compressed);
    entry.crc = static_cast<uint32_t>(crc);
    const auto end = position(archive);
    archive.seekp(static_cast<std::streamoff>(entry.offset) + 14);
    u32(archive, entry.crc); u32(archive, entry.compressed); u32(archive, entry.plain);
    archive.seekp(end);
    if (!archive) invalid("cannot finalize file header: " + entry.name);
}
void centralHeader(std::fstream& stream, const Entry& entry) {
    u32(stream, 0x02014b50); u16(stream, 0x0314); u16(stream, 20); u16(stream, utf8); u16(stream, 8);
    u16(stream, 0); u16(stream, date1980); u32(stream, entry.crc); u32(stream, entry.compressed); u32(stream, entry.plain);
    u16(stream, static_cast<uint16_t>(entry.name.size())); u16(stream, 0); u16(stream, 0);
    u16(stream, 0); u16(stream, 0); u32(stream, 0100644u << 16); u32(stream, entry.offset);
    stream.write(entry.name.data(), static_cast<std::streamsize>(entry.name.size()));
    position(stream);
}
}
void assertDistinctZipNames(const fs::path& outputRoot, const std::vector<fs::path>& archiveDestinations) {
    checkCancelled();
    if (archiveDestinations.empty()) return;
    if (outputRoot.empty()) invalid("ZIP output root must name a directory");
    auto parent = fs::absolute(outputRoot).lexically_normal();
    while (!fs::is_directory(parent)) {
        checkCancelled();
        if (fs::exists(parent)) invalid("ZIP output path contains a non-directory component: " + parent.u8string());
        const auto ancestor = parent.parent_path();
        if (ancestor.empty() || ancestor == parent) invalid("cannot find an existing ZIP output directory ancestor");
        parent = ancestor;
    }
    Staging staging(parent);
    for (const auto& destination : archiveDestinations) {
        checkCancelled();
        const auto name = destination.filename();
        safeRelative(name);
        const auto probe = staging.directory / name;
        // Ask the filesystem itself: UTF-8 byte comparison cannot detect its
        // Unicode case and normalization rules. Only private probes are used.
        if (fs::exists(probe)) throw std::runtime_error("ZIP filename collision on destination filesystem: " + name.u8string());
        std::ofstream file(probe, std::ios::binary | std::ios::trunc);
        if (!file) invalid("cannot probe ZIP filename: " + name.u8string());
        file.close();
        if (!file) invalid("cannot close ZIP filename probe: " + name.u8string());
    }
    checkCancelled();
}
void writeZip(const fs::path& rootPath, const std::vector<fs::path>& files, const std::string& prefix, const fs::path& output) {
    checkCancelled();
    if (rootPath.empty() || !fs::is_directory(rootPath) || fs::is_symlink(fs::symlink_status(rootPath))) invalid("root must be a real directory");
    const auto root = fs::weakly_canonical(fs::absolute(rootPath));
    const auto folder = fs::u8path(prefix);
    safeRelative(folder);
    if (folder.has_parent_path() || prefix.find('/') != std::string::npos) invalid("archive prefix must be one folder name");
    if (files.size() >= 0xffff) invalid("too many entries for classic ZIP (ZIP64 is not supported)");
    if (output.empty() || output.filename().empty() || output.filename() == "." || output.filename() == "..") invalid("output must name a file");
    const auto absolute = fs::absolute(output).lexically_normal();
    if (fs::is_symlink(fs::symlink_status(absolute))) invalid("symlink archive destination: " + output.u8string());
    const auto destination = fs::weakly_canonical(absolute.parent_path()) / absolute.filename();
    if (fs::exists(destination) && !fs::is_regular_file(destination)) invalid("archive destination is not a regular file");
    std::set<std::string> names;
    std::vector<Entry> entries;
    entries.reserve(files.size());
    for (const auto& relative : files) {
        checkCancelled();
        safeRelative(relative);
        safeInput(root, relative);
        const auto input = root / relative;
        std::error_code error;
        if (input.lexically_normal() == destination || (fs::exists(destination) && fs::equivalent(input, destination, error)))
            invalid("archive output would overwrite an input: " + relative.generic_u8string());
        const auto name = prefix + '/' + relative.generic_u8string();
        if (name.size() > std::numeric_limits<uint16_t>::max()) invalid("entry name exceeds classic ZIP limit");
        if (!names.insert(name).second) invalid("duplicate entry: " + name);
        const auto size = fs::file_size(input);
        if (size >= limit32) invalid("input exceeds classic ZIP size limit: " + name);
        entries.push_back({relative, name, static_cast<uint32_t>(size), 0, 0, 0});
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
    checkCancelled();
    fs::create_directories(destination.parent_path());
    Staging staging(destination.parent_path());
    const auto temporary = staging.directory / "archive.zip";
    std::fstream stream(temporary, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    if (!stream) invalid("cannot write archive staging file");
    for (auto& entry : entries) compress(stream, root, entry);
    const auto central = position(stream);
    for (const auto& entry : entries) { checkCancelled(); centralHeader(stream, entry); }
    const auto centralSize = position(stream) - central;
    u32(stream, 0x06054b50); u16(stream, 0); u16(stream, 0);
    u16(stream, static_cast<uint16_t>(entries.size())); u16(stream, static_cast<uint16_t>(entries.size()));
    u32(stream, centralSize); u32(stream, central); u16(stream, 0);
    position(stream);
    stream.flush();
    if (!stream) invalid("cannot flush archive staging file");
    stream.close();
    if (!stream) invalid("cannot close archive staging file");
    checkCancelled();
    // Publication is deliberately non-cancellable. Temporary file and target
    // share a filesystem; failure leaves an existing archive intact.
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING))
        throw fs::filesystem_error("Cannot publish ZIP archive", destination, std::error_code(GetLastError(), std::system_category()));
#else
    fs::rename(temporary, destination);
#endif
}
}
