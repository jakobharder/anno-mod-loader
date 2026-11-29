#include "fc.h"
#include <charconv>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>
#include <pugixml.hpp>

namespace annocodec {
namespace {
bool whitespace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
[[noreturn]] void invalid(const std::string& reason) {
    throw std::runtime_error("Invalid FC/CF7: " + reason);
}
void validateXml(std::string_view text) {
    if (text.find('\0') != std::string_view::npos) invalid("NUL in XML text");
    pugi::xml_document doc;
    // CF7 is an XML fragment with multiple top-level elements (DummyRoot, IdCounter, ...).
    auto result = doc.load_buffer(text.data(), text.size(), pugi::parse_full);
    if (!result) invalid(std::string("XML at byte ") + std::to_string(result.offset) + ": " + result.description());
    if (!doc.document_element()) invalid("missing XML elements");
}
void appendInt(std::string& out, int32_t value) {
    auto bits = static_cast<uint32_t>(value);
    for (unsigned shift = 0; shift < 32; shift += 8) out.push_back(static_cast<char>((bits >> shift) & 255));
}
int32_t readInt(std::string_view data, size_t& pos) {
    if (data.size() - pos < 4) invalid("truncated int32");
    uint32_t bits = 0;
    for (unsigned shift = 0; shift < 32; shift += 8)
        bits |= static_cast<uint32_t>(static_cast<unsigned char>(data[pos++])) << shift;
    // Avoid implementation-defined unsigned-to-signed overflow.
    return bits <= INT32_MAX ? static_cast<int32_t>(bits) :
        static_cast<int32_t>(static_cast<int64_t>(bits) - (int64_t{1} << 32));
}
int32_t parseInt(std::string_view text, size_t& pos) {
    while (pos < text.size() && whitespace(text[pos])) ++pos;
    const size_t start = pos;
    while (pos < text.size() && !whitespace(text[pos]) && text[pos] != ']') ++pos;
    auto token = text.substr(start, pos - start);
    if (!token.empty() && token.front() == '+') {
        token.remove_prefix(1);
        if (!token.empty() && token.front() == '-') invalid("invalid integer sign");
    }
    int32_t value = 0;
    auto result = std::from_chars(token.data(), token.data() + token.size(), value);
    if (token.empty() || result.ec != std::errc{} || result.ptr != token.data() + token.size())
        invalid("expected signed int32 at byte " + std::to_string(start));
    return value;
}
// Skip XML markup, including quoted attributes, comments and real XML CDATA.
// Binary payloads are handled separately, so embedded '<', ']' or NUL bytes never enter this scanner.
size_t markupEnd(std::string_view text, size_t pos) {
    for (auto pair : {std::pair<std::string_view, std::string_view>{"<!--", "-->"},
            {"<![CDATA[", "]]>"}, {"<?", "?>"}}) {
        if (text.substr(pos, pair.first.size()) == pair.first) {
            const auto end = text.find(pair.second, pos + pair.first.size());
            if (end == std::string_view::npos) invalid("unterminated XML markup");
            return end + pair.second.size();
        }
    }
    char quote = 0;
    for (size_t i = pos + 1; i < text.size(); ++i) {
        char c = text[i];
        if (quote) { if (c == quote) quote = 0; }
        else if (c == '\'' || c == '"') quote = c;
        else if (c == '>') return i + 1;
    }
    invalid("unterminated XML tag");
}
std::string convert(std::string_view input, bool encode) {
    if (encode) validateXml(input);
    std::string out;
    for (size_t pos = 0; pos < input.size();) {
        if (input[pos] == '<') {
            if (input.substr(pos, 9) == "<!DOCTYPE") invalid("DOCTYPE is unsupported");
            size_t end = markupEnd(input, pos);
            out.append(input.substr(pos, end - pos));
            pos = end;
        } else if (input.substr(pos, 6) == "CDATA[") {
            out += "CDATA[";
            pos += 6;
            int32_t count = encode ? parseInt(input, pos) : readInt(input, pos);
            if (count < 0 || count % 4) invalid("byte count must be nonnegative and divisible by four");
            if (encode) {
                appendInt(out, count);
                // Each textual value requires at least one character. Reject impossible lengths early.
                if (static_cast<size_t>(count / 4) > input.size() - pos) invalid("truncated integer list");
                for (int32_t i = 0; i < count / 4; ++i) appendInt(out, parseInt(input, pos));
                while (pos < input.size() && whitespace(input[pos])) ++pos;
            } else {
                if (static_cast<size_t>(count) > input.size() - pos) invalid("truncated binary payload");
                out += std::to_string(count);
                for (int32_t i = 0; i < count / 4; ++i) out += " " + std::to_string(readInt(input, pos));
            }
            if (pos >= input.size() || input[pos] != ']') invalid("byte count does not match payload or missing ']'");
            out += input[pos++];
        } else {
            out += input[pos++];
        }
    }
    if (!encode) validateXml(out);
    return out;
}
}
std::string decodeFc(std::string_view binary) { return convert(binary, false); }
std::string encodeFc(std::string_view cf7) { return convert(cf7, true); }
}
