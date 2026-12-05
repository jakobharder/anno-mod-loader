#include "internal.h"
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace annobuild {
std::string xmlCrlf(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' || text[i] == '\n') {
            if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
            result += "\r\n";
        } else result += text[i];
    }
    return result;
}
std::string readFile(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw std::runtime_error("Cannot read " + path.u8string());
    std::ostringstream data; data << stream.rdbuf();
    if (stream.bad()) throw std::runtime_error("Failed to read " + path.u8string());
    return data.str();
}
void writeFile(const fs::path& path, const std::string& data) {
    if (!path.parent_path().empty()) fs::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream || !stream.write(data.data(), static_cast<std::streamsize>(data.size())))
        throw std::runtime_error("Cannot write " + path.u8string());
}
Json readJson(const fs::path& path, const Json::parser_callback_t& callback) {
    // Replace comments with whitespace to preserve line numbers; respect quoted strings.
    auto text = readFile(path);
    if (text.compare(0, 3, "\xef\xbb\xbf") == 0) text.replace(0, 3, "   ");
    bool quoted = false, escape = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (quoted) { if (escape) escape = false; else if (c == '\\') escape = true; else if (c == '"') quoted = false; continue; }
        if (c == '"') { quoted = true; continue; }
        if (c != '/' || i + 1 >= text.size()) continue;
        if (text[i + 1] == '/') {
            text[i++] = ' '; text[i] = ' ';
            while (i + 1 < text.size() && text[i + 1] != '\n' && text[i + 1] != '\r') text[++i] = ' ';
        } else if (text[i + 1] == '*') {
            text[i++] = ' '; text[i] = ' '; bool closed = false;
            while (++i < text.size()) {
                if (text[i] == '*' && i + 1 < text.size() && text[i + 1] == '/') { text[i++] = ' '; text[i] = ' '; closed = true; break; }
                if (text[i] != '\n' && text[i] != '\r') text[i] = ' ';
            }
            if (!closed) throw std::runtime_error("Unterminated JSONC comment in " + path.u8string());
        }
    }
    quoted = false; escape = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (quoted) { if (escape) escape = false; else if (c == '\\') escape = true; else if (c == '"') quoted = false; continue; }
        if (c == '"') quoted = true;
        else if (c == ',') {
            auto next = text.find_first_not_of(" \t\n\r", i + 1);
            if (next != std::string::npos && (text[next] == ']' || text[next] == '}')) {
                // Removing a trailing comma must not turn [,] or {,} into valid JSON.
                auto previous = text.find_last_not_of(" \t\n\r", i - 1);
                if (previous != std::string::npos && text[previous] != '[' && text[previous] != '{' && text[previous] != ',') text[i] = ' ';
            }
        }
    }
    try { return Json::parse(text, callback); }
    catch (const Json::exception& error) { throw std::runtime_error(path.u8string() + ": " + error.what()); }
}
std::string base64(const std::string& data) {
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result; result.reserve((data.size() + 2) / 3 * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        unsigned a = static_cast<unsigned char>(data[i]), b = i + 1 < data.size() ? static_cast<unsigned char>(data[i + 1]) : 0,
            c = i + 2 < data.size() ? static_cast<unsigned char>(data[i + 2]) : 0;
        result += alphabet[a >> 2]; result += alphabet[((a & 3) << 4) | (b >> 4)];
        result += i + 1 < data.size() ? alphabet[((b & 15) << 2) | (c >> 6)] : '=';
        result += i + 2 < data.size() ? alphabet[c & 63] : '=';
    }
    return result;
}
bool contained(const fs::path& path, const fs::path& root) {
    auto p = fs::absolute(path).lexically_normal(), r = fs::absolute(root).lexically_normal();
    auto a = p.begin(), b = r.begin();
    for (; b != r.end(); ++a, ++b) if (a == p.end() || *a != *b) return false;
    return true;
}
// Persistent cache fingerprints, not download authenticity checks.
std::string fingerprintText(const std::string& text) {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : text) { hash ^= c; hash *= 1099511628211ull; }
    std::ostringstream out; out << std::hex << hash << ':' << std::dec << text.size(); return out.str();
}
std::string fingerprint(const fs::path& path, const std::set<fs::path>& excluded) {
    if (!fs::exists(path)) return "missing";
    if (fs::is_regular_file(path)) return fingerprintText(readFile(path));
    if (!fs::is_directory(path)) throw std::runtime_error("Unsupported build input: " + path.u8string());
    std::vector<fs::path> files;
    for (auto it = fs::recursive_directory_iterator(path); it != fs::recursive_directory_iterator(); ++it) {
        bool skip = it->path().filename() == ".git" || it->path().filename() == ".modcache";
        for (const auto& entry : excluded) if (contained(it->path(), entry)) skip = true;
        if (skip) { if (it->is_directory()) it.disable_recursion_pending(); continue; }
        if (it->is_symlink() && it->is_directory()) throw std::runtime_error("Symlink input directory is unsupported: " + it->path().u8string());
        if (it->is_regular_file()) files.push_back(it->path());
    }
    std::sort(files.begin(), files.end()); std::string identity;
    for (const auto& file : files) identity += file.lexically_relative(path).generic_u8string() + '\0' + fingerprint(file) + '\n';
    return fingerprintText(identity);
}
}
