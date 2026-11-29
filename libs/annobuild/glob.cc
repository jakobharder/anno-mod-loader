#include "build.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <set>
#include <stdexcept>

namespace annobuild {
namespace {
constexpr size_t expansionLimit = 4096;

std::string normalized(std::string value) {
    std::replace(value.begin(), value.end(), '\\', '/');
    while (value.rfind("./", 0) == 0) value.erase(0, 2);
    return value;
}

[[noreturn]] void invalid(const std::string& pattern, const std::string& detail) {
    throw std::runtime_error("Invalid build glob '" + pattern + "': " + detail);
}

size_t classEnd(const std::string& text, size_t open, const std::string& pattern) {
    size_t end = open + 1;
    if (end < text.size() && (text[end] == '!' || text[end] == '^')) ++end;
    if (end < text.size() && text[end] == ']') ++end;
    end = text.find(']', end);
    if (end == std::string::npos) invalid(pattern, "unclosed character class");
    return end;
}

// Braces expand before path segments are parsed, so alternatives may include '/'.
void expand(const std::string& pattern, std::vector<std::string>& result) {
    size_t open = std::string::npos;
    int depth = 0;
    std::vector<size_t> commas;
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] == '[') {
            i = classEnd(pattern, i, pattern);
        } else if (pattern[i] == '{') {
            if (depth++ == 0) open = i;
        } else if (pattern[i] == ',' && depth == 1) commas.push_back(i);
        else if (pattern[i] == '}') {
            if (depth == 0) invalid(pattern, "unmatched closing brace");
            if (--depth != 0) continue;
            if (commas.empty()) continue; // A non-alternative brace pair is literal.
            const std::string prefix = pattern.substr(0, open), suffix = pattern.substr(i + 1);
            size_t start = open + 1;
            commas.push_back(i);
            for (size_t end : commas) {
                expand(prefix + pattern.substr(start, end - start) + suffix, result);
                start = end + 1;
            }
            return;
        }
    }
    if (depth != 0) invalid(pattern, "unclosed brace");
    if (result.size() >= expansionLimit) invalid(pattern, "too many brace alternatives");
    result.push_back(pattern);
}

std::string literal(char ch) {
    if (std::string(".^$|()[]{}*+?\\").find(ch) != std::string::npos) return std::string("\\") + ch;
    return std::string(1, ch);
}

// Translate one segment. Negative extglobs include the remaining suffix in
// their lookahead: !(propsonly)*.gltf excludes the complete propsonly prefix.
std::string segmentRegex(const std::string& text, const std::string& pattern, const std::string& tail = "") {
    std::string result;
    for (size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (i + 1 < text.size() && text[i + 1] == '(' && std::string("@?*+!").find(ch) != std::string::npos) {
            const size_t open = i + 1;
            size_t end = open + 1, begin = end;
            int depth = 1;
            std::vector<std::string> alternatives;
            for (; end < text.size(); ++end) {
                if (text[end] == '[') {
                    end = classEnd(text, end, pattern);
                } else if (text[end] == '(') ++depth;
                else if (text[end] == ')') {
                    if (--depth == 0) break;
                } else if (text[end] == '|' && depth == 1) {
                    alternatives.push_back(text.substr(begin, end - begin));
                    begin = end + 1;
                }
            }
            if (depth != 0) invalid(pattern, "unclosed extglob");
            alternatives.push_back(text.substr(begin, end - begin));
            const std::string suffix = segmentRegex(text.substr(end + 1), pattern, tail);
            std::string group;
            bool first = true;
            for (const auto& alternative : alternatives) {
                if (!first) group += '|';
                first = false;
                group += segmentRegex(alternative, pattern, suffix + tail);
            }
            if (ch == '!') return result + "(?!(?:" + group + ")" + suffix + tail + "$)[^/]*" + suffix;
            result += "(?:" + group + ")";
            if (ch != '@') result += ch;
            i = end;
        } else if (ch == '*') result += "[^/]*";
        else if (ch == '?') result += "[^/]";
        else if (ch == '[') {
            const size_t end = classEnd(text, i, pattern);
            std::string body = text.substr(i + 1, end - i - 1);
            if (body.empty()) invalid(pattern, "empty character class");
            if (body[0] == '!') body[0] = '^';
            const size_t first = body[0] == '^' ? 1 : 0;
            // libc++ accepts reversed ranges that libstdc++ rejects. Validate
            // them explicitly so malformed patterns fail on every platform.
            for (size_t index = first + 1; index + 1 < body.size(); ++index)
                if (body[index] == '-' && static_cast<unsigned char>(body[index - 1]) > static_cast<unsigned char>(body[index + 1]))
                    invalid(pattern, "reversed character-class range");
            if (first < body.size() && body[first] == ']') body.insert(first, "\\");
            result += '[' + body + ']';
            i = end;
        } else result += literal(ch);
    }
    return result;
}

std::vector<std::string> segments(const std::string& value) {
    std::vector<std::string> result;
    size_t start = 0;
    while (start < value.size()) {
        const size_t end = value.find('/', start);
        result.push_back(value.substr(start, end == std::string::npos ? end : end - start));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return result;
}

struct Segment {
    std::string text;
    std::regex regex;
    bool globstar = false, dot = false;
};

class Glob {
    std::vector<std::vector<Segment>> choices;
public:
    explicit Glob(const std::string& raw) {
        const auto pattern = normalized(raw);
        if (pattern.empty()) invalid(raw, "empty pattern");
        std::vector<std::string> alternatives;
        expand(pattern, alternatives);
        for (const auto& alternative : alternatives) {
            std::vector<Segment> parsed;
            for (const auto& text : segments(alternative)) {
                if (text.empty() || text == "..") invalid(raw, "empty or parent path segment");
                if (text == ".") continue;
                const bool globstar = text == "**";
                try {
                    parsed.push_back({text, std::regex(globstar ? "" : "^(?:" + segmentRegex(text, raw) + ")$"), globstar, text[0] == '.'});
                } catch (const std::regex_error&) { invalid(raw, "invalid character class or extglob"); }
            }
            choices.push_back(std::move(parsed));
        }
    }

    bool matches(const std::string& raw) const {
        const auto path = segments(normalized(raw));
        for (const auto& choice : choices) {
            // Directory globstar is a complete segment and can match no directory.
            std::vector<std::vector<bool>> state(choice.size() + 1, std::vector<bool>(path.size() + 1));
            state[0][0] = true;
            for (size_t i = 0; i < choice.size(); ++i) {
                const auto& part = choice[i];
                for (size_t j = 0; j <= path.size(); ++j) {
                    if (!state[i][j]) continue;
                    if (part.globstar) {
                        state[i + 1][j] = true;
                        if (j < path.size() && !path[j].empty() && path[j][0] != '.') state[i][j + 1] = true;
                    } else if (j < path.size() && !path[j].empty() && (path[j][0] != '.' || part.dot)
                               && std::regex_match(path[j], part.regex)) state[i + 1][j + 1] = true;
                }
            }
            if (state.back().back()) return true;
        }
        return false;
    }

    bool explicitDirectory(const std::string& directory) const {
        for (const auto& choice : choices)
            for (const auto& part : choice)
                if (!part.globstar && (directory[0] == '.' ? part.dot : part.text == directory)
                    && std::regex_match(directory, part.regex)) return true;
        return false;
    }
};
}

bool matchesGlob(const std::string& path, const std::string& pattern) {
    return Glob(pattern).matches(path);
}

std::vector<fs::path> selectFiles(const fs::path& root, const std::string& pattern) {
    const Glob glob(pattern); // Validate even when the source tree is empty.
    std::vector<fs::path> result;
    for (fs::recursive_directory_iterator it(root), end; it != end; ++it) {
        const auto& entry = *it;
        const auto status = entry.symlink_status();
        if (fs::is_symlink(status)) { it.disable_recursion_pending(); continue; }
        if (fs::is_directory(status)) {
            const auto name = entry.path().filename().u8string();
            if ((!name.empty() && name[0] == '.') || name == "out")
                if (!glob.explicitDirectory(name)) it.disable_recursion_pending();
        } else if (fs::is_regular_file(status)) {
            const auto relative = entry.path().lexically_relative(root);
            if (glob.matches(relative.generic_u8string())) result.push_back(relative);
        }
    }
    std::sort(result.begin(), result.end(), [](const fs::path& a, const fs::path& b) { return a.generic_u8string() < b.generic_u8string(); });
    return result;
}
}
