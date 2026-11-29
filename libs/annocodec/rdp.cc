#include "rdp.h"
#include <charconv>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>
#include <utility>
#include <pugixml.hpp>

namespace annocodec {
namespace {
[[noreturn]] void invalid(const std::string& reason) { throw std::runtime_error("Invalid RDP: " + reason); }
bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
struct Number { unsigned width; int32_t minimum, maximum; };
Number number(std::string_view name) {
    if (name == "P_Starts" || name == "P_Ends") return {2, 0, 65535};
    if (name == "T_Positions") return {2, -32768, 32767};
    if (name == "P_Materials" || name == "T_Rotations" || name == "T_Scales" || name == "T_Colors") return {1, 0, 255};
    invalid("unsupported binary array '" + std::string(name) + "'");
}
void validate(std::string_view xml) {
    if (xml.find('\0') != std::string_view::npos) invalid("NUL in XML");
    pugi::xml_document doc;
    const auto result = doc.load_buffer(xml.data(), xml.size(), pugi::parse_full);
    if (!result) invalid(std::string("XML at byte ") + std::to_string(result.offset) + ": " + result.description());
    unsigned roots = 0;
    for (auto node : doc.children()) {
        if (node.type() == pugi::node_doctype) invalid("DOCTYPE is unsupported");
        if (node.type() == pugi::node_element) {
            if (std::string_view(node.name()) != "Content") invalid("expected Content root");
            ++roots;
        }
    }
    if (roots != 1) invalid("expected one Content root");
    if (!doc.document_element().first_child()) invalid("empty Content");
}
uint32_t read(std::string_view input, size_t& pos, unsigned width) {
    if (input.size() - pos < width) invalid("truncated array length");
    uint32_t value = 0;
    for (unsigned i = 0; i < width; ++i) value |= uint32_t(static_cast<unsigned char>(input[pos++])) << (8 * i);
    return value;
}
void write(std::string& out, uint32_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) out += static_cast<char>((value >> (8 * i)) & 255);
}
size_t tagEnd(std::string_view input, size_t pos) {
    char quote = 0;
    for (size_t i = pos + 1; i < input.size(); ++i) {
        const auto c = input[i];
        if (quote) { if (c == quote) quote = 0; }
        else if (c == '\'' || c == '"') quote = c;
        else if (c == '>') return i + 1;
    }
    invalid("unterminated XML tag");
}
std::string convert(std::string_view input, bool encode) {
    if (encode) validate(input);
    std::string out = encode ? "" : "<Content>";
    std::vector<std::string> elements;
    for (size_t pos = 0; pos < input.size();) {
        if (input.substr(pos, 6) == "CDATA[") {
            if (elements.empty()) invalid("array outside Content");
            const auto type = number(elements.back());
            pos += 6;
            out += "CDATA[";
            if (encode) {
                std::string bytes;
                while (pos < input.size()) {
                    while (pos < input.size() && space(input[pos])) ++pos;
                    if (pos == input.size() || input[pos] == ']') break;
                    const auto start = pos;
                    while (pos < input.size() && !space(input[pos]) && input[pos] != ']') ++pos;
                    auto token = input.substr(start, pos - start);
                    if (!token.empty() && token.front() == '+') {
                        token.remove_prefix(1);
                        if (!token.empty() && token.front() == '-') invalid("invalid integer sign");
                    }
                    int32_t value = 0;
                    const auto parsed = std::from_chars(token.data(), token.data() + token.size(), value);
                    if (token.empty() || (token.front() == '-' && type.minimum == 0) || parsed.ec != std::errc{}
                        || parsed.ptr != token.data() + token.size() || value < type.minimum || value > type.maximum)
                        invalid("invalid " + elements.back() + " integer at byte " + std::to_string(start));
                    write(bytes, static_cast<uint32_t>(value), type.width);
                }
                if (bytes.size() > INT32_MAX) invalid("array too large");
                write(out, static_cast<uint32_t>(bytes.size()), 4);
                out += bytes;
            } else {
                const auto count = read(input, pos, 4);
                if (count > INT32_MAX || count % type.width || count > input.size() - pos) invalid("invalid or truncated array byte count");
                const auto end = pos + count;
                bool first = true;
                while (pos < end) {
                    const auto bits = read(input, pos, type.width);
                    const auto value = type.minimum < 0 && bits > 32767 ? static_cast<int32_t>(bits) - 65536 : static_cast<int32_t>(bits);
                    if (!first) out += ' ';
                    first = false;
                    out += std::to_string(value);
                }
            }
            if (pos >= input.size() || input[pos] != ']') invalid("missing array terminator or byte count mismatch");
            out += input[pos++];
        } else if (input[pos] == '<') {
            // Skip markup atomically so apparent binary markers inside comments/attributes stay literal.
            size_t end = 0;
            for (const auto& pair : {std::pair<std::string_view, std::string_view>{"<!--", "-->"}, {"<![CDATA[", "]]>"}, {"<?", "?>"}}) {
                if (input.substr(pos, pair.first.size()) == pair.first) {
                    const auto closing = input.find(pair.second, pos + pair.first.size());
                    if (closing == std::string_view::npos) invalid("unterminated XML markup");
                    end = closing + pair.second.size(); break;
                }
            }
            if (end) {
                if (!(encode && input.substr(pos, 5) == "<?xml")) out.append(input.substr(pos, end - pos));
                pos = end; continue;
            }
            end = tagEnd(input, pos);
            if (input.substr(pos, 2) == "<!") invalid("unsupported XML declaration");
            const bool closing = input.substr(pos, 2) == "</";
            size_t start = pos + (closing ? 2 : 1), nameEnd = start;
            while (nameEnd < end && !space(input[nameEnd]) && input[nameEnd] != '/' && input[nameEnd] != '>') ++nameEnd;
            auto name = input.substr(start, nameEnd - start);
            if (closing) {
                if (elements.empty()) invalid("unexpected closing tag");
                // Shipped RDPs may use the game's abbreviated </> closing tags.
                if (name.empty() && !encode) out += "</" + elements.back() + ">";
                else {
                    if (name != elements.back()) invalid("mismatched closing tag");
                    if (!(encode && elements.size() == 1)) out.append(input.substr(pos, end - pos));
                }
                elements.pop_back();
            } else {
                if (name.empty()) invalid("empty tag name");
                const bool wrapper = encode && elements.empty() && name == "Content";
                if (input[end - 2] != '/') elements.emplace_back(name);
                if (!wrapper) out.append(input.substr(pos, end - pos));
            }
            pos = end;
        } else out += input[pos++];
    }
    if (!elements.empty()) invalid("unclosed element");
    if (!encode) { out += "</Content>"; validate(out); }
    return out;
}
}
std::string decodeRdp(std::string_view binary) { return convert(binary, false); }
std::string encodeRdp(std::string_view xml) { return convert(xml, true); }
}
