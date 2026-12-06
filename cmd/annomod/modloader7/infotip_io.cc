#include "infotip_io.h"
#include "xml_filedb_reader.h"
#include "pugixml.hpp"
#include "spdlog/fmt/fmt.h"

#include <bit>
#include <charconv>
#include <codecvt>
#include <cstdint>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace modloader7_detail {
namespace {
enum class Type { Integer, Boolean, Float, Utf8, Utf16 };
Type type(std::string_view name) {
    if (name == "Condition") return Type::Utf8;
    if (name == "ExpectedValueBool" || name == "IsTemplate") return Type::Boolean;
    if (name == "ExpectedValueFloat") return Type::Float;
    for (auto text : {"Text", "ValueText", "IconText", "HeadlineText", "SublineText", "ColorText", "Source", "Name"})
        if (name == text) return Type::Utf16;
    return Type::Integer;
}
[[noreturn]] void invalid() { throw std::runtime_error("Invalid Anno 1800 infotip FileDB."); }
void validateUtf16(std::u16string_view text) {
    for (size_t i = 0; i < text.size(); ++i) {
        const auto unit = text[i];
        if (unit >= 0xd800 && unit <= 0xdbff) {
            if (++i == text.size() || text[i] < 0xdc00 || text[i] > 0xdfff) invalid();
        } else if (unit >= 0xdc00 && unit <= 0xdfff) invalid();
    }
}
uint32_t number(std::string_view bytes, size_t offset, size_t width = 4) {
    if (offset > bytes.size() || width > bytes.size() - offset) invalid();
    uint32_t value = 0;
    for (size_t i = 0; i < width; ++i) value |= uint32_t(static_cast<unsigned char>(bytes[offset + i])) << (8 * i);
    return value;
}
void append(std::string& bytes, uint32_t value, size_t width = 4) {
    for (size_t i = 0; i < width; ++i) bytes += static_cast<char>(value >> (8 * i));
}
void pad(std::string& bytes, size_t size) { bytes.append((8 - size % 8) % 8, '\0'); }
std::string decode(std::string_view bytes, std::string_view name) {
    switch (type(name)) {
    case Type::Utf8: return std::string(bytes);
    case Type::Utf16: {
        if (bytes.size() % 2) invalid();
        std::u16string text;
        for (size_t i = 0; i < bytes.size(); i += 2) text += static_cast<char16_t>(number(bytes, i, 2));
        validateUtf16(text);
        std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t> converter;
        auto value = converter.to_bytes(text);
        if (converter.converted() != text.size()) invalid();
        return value;
    }
    case Type::Boolean:
        if (bytes.size() != 1 && bytes.size() != 4) invalid();
        return number(bytes, 0, bytes.size()) ? "True" : "False";
    case Type::Float:
        if (bytes.size() != 4) invalid();
        return fmt::format("{}", std::bit_cast<float>(number(bytes, 0)));
    default:
        if (bytes.size() != 4) invalid();
        return fmt::format("{}", std::bit_cast<int32_t>(number(bytes, 0)));
    }
}
std::string encode(std::string_view text, std::string_view name) {
    std::string bytes;
    switch (type(name)) {
    case Type::Utf8: return std::string(text);
    case Type::Utf16: {
        std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t> converter;
        const auto value = converter.from_bytes(text.data(), text.data() + text.size());
        if (converter.converted() != text.size()) invalid();
        validateUtf16(value);
        for (auto unit : value) append(bytes, unit, 2);
        break;
    }
    case Type::Boolean: {
        std::string lower(text);
        for (auto& ch : lower) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
        bytes += lower == "true" || lower == "1" ? '\1' : '\0';
        break;
    }
    case Type::Float: {
        float value = 0;
        std::istringstream input{std::string(text)};
        input.imbue(std::locale::classic());
        input >> value;
        append(bytes, std::bit_cast<uint32_t>(value));
        break;
    }
    default: {
        int32_t value = 0;
        std::from_chars(text.data(), text.data() + text.size(), value);
        append(bytes, std::bit_cast<uint32_t>(value));
        break;
    }
    }
    return bytes;
}
std::shared_ptr<pugi::xml_document> readInfotips(std::string_view bytes) {
    if (bytes.size() < 16 || number(bytes, bytes.size() - 8) != 8 || number(bytes, bytes.size() - 4) != 0xfffffffdu) invalid();
    const auto tags = number(bytes, bytes.size() - 16), attributes = number(bytes, bytes.size() - 12);
    if (tags > attributes || attributes > bytes.size() - 16) invalid();
    std::map<uint32_t, std::string> names{{1, "None"}, {32768, "None"}};
    const auto table = [&](size_t offset, size_t end, bool attribute) {
        const auto count = number(bytes, offset);
        offset += 4;
        if (offset > end || count > (end - offset) / 3) invalid();
        size_t text = offset + count * 2;
        for (uint32_t i = 0; i < count; ++i) {
            const auto id = number(bytes, offset + i * 2, 2);
            const auto zero = bytes.find('\0', text);
            if (zero == std::string_view::npos || zero >= end || (id >= 32768) != attribute || names.contains(id)) invalid();
            names[id] = std::string(bytes.substr(text, zero - text));
            text = zero + 1;
        }
    };
    table(tags, attributes, false);
    table(attributes, bytes.size() - 16, true);
    auto doc = std::make_shared<pugi::xml_document>();
    std::vector<pugi::xml_node> stack{doc->append_child("Content")};
    size_t offset = 0;
    while (offset < tags) {
        if (tags - offset < 8 || stack.empty()) invalid();
        const auto size = number(bytes, offset), id = number(bytes, offset + 4);
        offset += 8;
        if (size > tags - offset) invalid();
        if (std::bit_cast<int32_t>(id) <= 0) {
            if (size) invalid();
            stack.pop_back();
        } else {
            if (!names.contains(id)) invalid();
            auto node = stack.back().append_child(names.at(id).c_str());
            if (id >= 32768) {
                if (size) node.text().set(decode(bytes.substr(offset, size), names.at(id)).c_str());
                const auto aligned = (uint64_t(size) + 7) / 8 * 8;
                if (aligned > tags - offset) invalid();
                offset += aligned;
            } else {
                if (size || stack.size() >= 256) invalid();
                stack.push_back(node);
            }
        }
    }
    if (!stack.empty()) invalid();
    return doc;
}
void writeInfotips(pugi::xml_document* doc, std::ostream& out) {
    xmlops7::FileDbWriter::fix_counts(doc);
    std::string bytes;
    std::map<std::string, uint32_t> tags{{"None", 1}}, attributes{{"None", 32768}};
    std::map<uint32_t, std::string> tagNames, attributeNames;
    uint32_t count = 1;
    const auto write = [&](const auto& self, pugi::xml_node parent, size_t depth) -> void {
        if (depth > 256) invalid();
        for (auto node : parent.children()) {
            ++count;
            const bool attribute = node.first_child().type() == pugi::node_pcdata;
            auto& ids = attribute ? attributes : tags;
            auto& names = attribute ? attributeNames : tagNames;
            const std::string name = node.name();
            if (!ids.contains(name)) {
                auto id = (attribute ? 32768 : 1) + ids.size();
                if (id > (attribute ? 65535 : 32767)) invalid();
                ids[name] = id;
                names[id] = name;
            }
            const auto data = attribute ? encode(node.child_value(), name) : std::string();
            append(bytes, static_cast<uint32_t>(data.size()));
            append(bytes, ids.at(name));
            if (attribute) { bytes += data; pad(bytes, data.size()); }
            else self(self, node, depth + 1);
        }
        append(bytes, 0); append(bytes, 0);
    };
    write(write, doc->child("Content"), 0);
    const auto table = [&](const auto& names) {
        const auto offset = bytes.size();
        append(bytes, static_cast<uint32_t>(names.size()));
        for (const auto& [id, name] : names) append(bytes, id, 2);
        for (const auto& [id, name] : names) { bytes += name; bytes += '\0'; }
        pad(bytes, bytes.size() - offset);
        return offset;
    };
    const auto tagOffset = table(tagNames), attributeOffset = table(attributeNames);
    append(bytes, 0); append(bytes, count);
    append(bytes, static_cast<uint32_t>(tagOffset)); append(bytes, static_cast<uint32_t>(attributeOffset));
    append(bytes, 8); append(bytes, 0xfffffffdu);
    out.write(bytes.data(), bytes.size());
}
}

std::shared_ptr<pugi::xml_document> ToolSerializer::read(const void* data, size_t size, const std::filesystem::path& path) {
    if (path.filename() == "export.bin") return readInfotips({static_cast<const char*>(data), size});
    return XmlAutoSerializer::read(data, size, path);
}
void ToolSerializer::write(pugi::xml_document* doc, std::ostream& out, const std::filesystem::path& path, bool format) {
    if (path.filename() == "export.bin") writeInfotips(doc, out);
    else XmlAutoSerializer::write(doc, out, path, format);
}
}
