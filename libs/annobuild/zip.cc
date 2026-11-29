#include "internal.h"
#include <algorithm>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <zlib.h>

namespace annobuild {
namespace {
uint16_t u16(const std::string& data, size_t offset) {
    if (offset > data.size() || data.size() - offset < 2) throw std::runtime_error("Truncated ZIP archive");
    return static_cast<unsigned char>(data[offset]) | (static_cast<unsigned char>(data[offset + 1]) << 8);
}
uint32_t u32(const std::string& data, size_t offset) { return u16(data, offset) | (uint32_t(u16(data, offset + 2)) << 16); }
void bounds(const std::string& data, size_t offset, size_t size) {
    if (offset > data.size() || size > data.size() - offset) throw std::runtime_error("Truncated ZIP archive");
}
}
void extractZip(const fs::path& archive, const fs::path& destination) {
    auto data = readFile(archive);
    if (data.size() < 22) throw std::runtime_error("Invalid ZIP archive: " + archive.u8string());
    size_t end = data.size() - 22; bool found = false;
    for (size_t distance = 0; distance <= 65535 && distance <= data.size() - 22; ++distance) {
        end = data.size() - 22 - distance;
        if (u32(data, end) == 0x06054b50 && end + 22 + u16(data, end + 20) == data.size()) { found = true; break; }
    }
    if (!found || u16(data, end + 4) || u16(data, end + 6) || u16(data, end + 8) != u16(data, end + 10))
        throw std::runtime_error("Invalid or multi-disk ZIP archive");
    size_t count = u16(data, end + 10), offset = u32(data, end + 16), centralEnd = offset + u32(data, end + 12);
    if (count == 0xffff || offset == 0xffffffff || centralEnd > end) throw std::runtime_error("Unsupported ZIP64 or invalid ZIP directory");
    std::set<std::string> paths; uint64_t totalSize = 0;
    for (size_t index = 0; index < count; ++index) {
        bounds(data, offset, 46);
        if (u32(data, offset) != 0x02014b50) throw std::runtime_error("Invalid ZIP central directory");
        auto flags = u16(data, offset + 8), method = u16(data, offset + 10);
        uint32_t crc = u32(data, offset + 16), compressed = u32(data, offset + 20), plain = u32(data, offset + 24);
        size_t nameLength = u16(data, offset + 28), extraLength = u16(data, offset + 30), commentLength = u16(data, offset + 32);
        size_t local = u32(data, offset + 42);
        bounds(data, offset + 46, nameLength + extraLength + commentLength);
        auto name = data.substr(offset + 46, nameLength); std::replace(name.begin(), name.end(), '\\', '/');
        if (name.empty() || name[0] == '/' || name.find(':') != std::string::npos || name.find('\0') != std::string::npos)
            throw std::runtime_error("Unsafe ZIP path: " + name);
        fs::path relative = fs::u8path(name);
        for (const auto& component : relative) if (component == "..") throw std::runtime_error("Unsafe ZIP path: " + name);
        relative = relative.lexically_normal();
        if (relative == "." || !paths.insert(relative.generic_u8string()).second) throw std::runtime_error("Duplicate or empty ZIP entry: " + name);
        unsigned mode = u32(data, offset + 38) >> 16;
        if ((mode & 0170000) == 0120000) throw std::runtime_error("Symlinks are unsupported in bundles: " + name);
        if (flags & 1 || (method != 0 && method != 8)) throw std::runtime_error("Encrypted or unsupported ZIP compression: " + name);
        totalSize += plain;
        if (plain > 512u * 1024 * 1024 || totalSize > 2ull * 1024 * 1024 * 1024) throw std::runtime_error("Bundle exceeds extraction size limit");
        bounds(data, local, 30);
        if (u32(data, local) != 0x04034b50) throw std::runtime_error("Invalid ZIP file header");
        size_t payload = local + 30 + u16(data, local + 26) + u16(data, local + 28);
        bounds(data, payload, compressed);
        if (name.back() == '/') fs::create_directories(destination / relative);
        else {
            if (fs::exists(destination / relative)) throw std::runtime_error("Bundle file collision: " + name);
            std::string content;
            if (method == 0) { if (compressed != plain) throw std::runtime_error("Invalid stored ZIP size"); content = data.substr(payload, plain); }
            else {
                content.resize(std::max<uint32_t>(plain, 1)); z_stream stream{};
                stream.next_in = reinterpret_cast<Bytef*>(data.data() + payload); stream.avail_in = compressed;
                stream.next_out = reinterpret_cast<Bytef*>(content.data()); stream.avail_out = static_cast<uInt>(content.size());
                if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) throw std::runtime_error("Cannot initialize ZIP decompression");
                int result = inflate(&stream, Z_FINISH); inflateEnd(&stream);
                if (result != Z_STREAM_END || stream.total_out != plain || stream.total_in != compressed) throw std::runtime_error("Invalid ZIP compressed data: " + name);
                content.resize(plain);
            }
            if (crc32(0, reinterpret_cast<const Bytef*>(content.data()), static_cast<uInt>(content.size())) != crc)
                throw std::runtime_error("ZIP checksum mismatch: " + name);
            writeFile(destination / relative, content);
        }
        offset += 46 + nameLength + extraLength + commentLength;
        if (offset > centralEnd) throw std::runtime_error("Invalid ZIP directory size");
    }
    if (offset != centralEnd) throw std::runtime_error("Invalid ZIP directory size");
}
}
