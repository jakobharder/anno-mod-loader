#include "serve.h"
#include "rda.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {
using nlohmann::json;
namespace fs = std::filesystem;
constexpr uint32_t maxHeader = 64 * 1024;
constexpr size_t maxPayload = 128 * 1024 * 1024;

// Directory tables stay in Source. This inexpensive signature also notices added
// archives and database changes, before a request can reuse stale archive handles.
std::string revision(const fs::path& source) {
    std::vector<fs::path> files;
    if (fs::is_regular_file(source)) files.push_back(source);
    else for (const auto& directory : {source, source / "maindata", source / "addondata"}) {
        if (!fs::is_directory(directory)) continue;
        files.push_back(directory);
        for (const auto& file : fs::directory_iterator(directory)) {
            auto name = gamedata::key(file.path().filename().u8string());
            if (file.is_regular_file() && (gamedata::key(file.path().extension().u8string()) == ".rda"
                || name == "file.db" || name == "file_h.db")) files.push_back(file.path());
        }
    }
    std::sort(files.begin(), files.end());
    std::ostringstream result;
    for (const auto& file : files) {
        const auto elapsed = fs::last_write_time(file).time_since_epoch();
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(elapsed);
        result << file.u8string() << ':' << seconds.count() << ':'
            << std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed - seconds).count();
        if (fs::is_regular_file(file)) result << ':' << fs::file_size(file);
        result << '\n';
    }
    return result.str();
}
void respond(json header, const std::vector<char>& payload = {}) {
    header["byteLength"] = payload.size();
    const auto text = header.dump(-1, ' ', false, json::error_handler_t::replace);
    if (text.size() > maxHeader) throw std::runtime_error("Response header exceeds limit");
    const auto length = static_cast<uint32_t>(text.size());
    const std::array<char, 4> prefix = {char(length), char(length >> 8), char(length >> 16), char(length >> 24)};
    std::cout.write(prefix.data(), prefix.size());
    std::cout.write(text.data(), text.size());
    if (!payload.empty()) std::cout.write(payload.data(), payload.size());
    std::cout.flush();
    if (!std::cout) throw std::runtime_error("Cannot write session response");
}
}

int serveCommand(int argc, const char** argv) {
    fs::path source;
    bool stdio = false;
    for (int i = 0; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--stdio" && !stdio) stdio = true;
        else if (option == "--source" && source.empty() && i + 1 < argc) source = fs::u8path(argv[++i]);
        else throw std::runtime_error("Invalid serve argument: " + option);
    }
    if (!stdio || source.empty()) throw std::runtime_error("Use annomod serve --stdio --source <game-data source>");
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    source = fs::absolute(source).lexically_normal();
    std::unique_ptr<gamedata::Source> reader;
    std::string previousRevision;
    size_t generation = 0;
    while (true) {
        std::array<unsigned char, 4> prefix{};
        std::cin.read(reinterpret_cast<char*>(prefix.data()), prefix.size());
        if (std::cin.gcount() == 0 && std::cin.eof()) return 0;
        if (std::cin.gcount() != 4) throw std::runtime_error("Truncated session frame");
        const uint32_t length = uint32_t(prefix[0]) | uint32_t(prefix[1]) << 8 | uint32_t(prefix[2]) << 16 | uint32_t(prefix[3]) << 24;
        if (!length || length > maxHeader) throw std::runtime_error("Invalid session frame length");
        std::string text(length, '\0');
        if (!std::cin.read(text.data(), text.size())) throw std::runtime_error("Truncated session request");
        json id = nullptr;
        const auto started = std::chrono::steady_clock::now();
        const auto elapsed = [](auto from) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count(); };
        double revisionMs = 0, openMs = 0, readMs = 0;
        const auto timings = [&] { return json{{"revisionMs", revisionMs}, {"openMs", openMs}, {"readMs", readMs},
            {"indexMs", reader ? reader->lastIndexReadMs() : 0}, {"totalMs", elapsed(started)}}; };
        try {
            const auto request = json::parse(text);
            if (!request.is_object() || !request.contains("id") || !request["id"].is_number_unsigned())
                throw std::runtime_error("Request requires an unsigned integer id");
            id = request["id"];
            const auto method = request.at("method").get<std::string>();
            if (method == "hello") {
                respond({{"id", id}, {"ok", true}, {"protocolVersion", 1}, {"methods", {"read", "stat", "readDirectory"}}});
                continue;
            }
            if (method != "read" && method != "stat" && method != "readDirectory") throw std::runtime_error("Unsupported session method: " + method);
            const auto relative = request.at("path").get<std::string>();
            if (method == "read" || !relative.empty()) gamedata::safePath(relative);
            auto phase = std::chrono::steady_clock::now();
            const auto current = revision(source);
            revisionMs = elapsed(phase); phase = std::chrono::steady_clock::now();
            if (!reader || reader->isExtracted() || current != previousRevision) {
                // Release stale handles first, including on Windows.
                reader.reset();
                reader = std::make_unique<gamedata::Source>(source);
                reader->prepareReadIndex();
                previousRevision = current;
                ++generation;
            }
            openMs = elapsed(phase); phase = std::chrono::steady_clock::now();
            if (method != "read") {
                json result;
                const auto serialize = [](const gamedata::FileInfo& info) {
                    return json{{"name", info.name}, {"type", info.directory ? "directory" : "file"}, {"size", info.size}};
                };
                if (method == "stat") result = serialize(reader->stat(relative));
                else {
                    result = json::array();
                    for (const auto& info : reader->readDirectory(relative)) result.push_back(serialize(info));
                }
                const auto text = result.dump();
                if (text.size() > maxPayload) throw std::runtime_error("Session listing exceeds 128 MiB limit");
                respond({{"id", id}, {"ok", true}, {"generation", generation}}, std::vector<char>(text.begin(), text.end()));
                continue;
            }
            std::vector<char> bytes;
            try { bytes = reader->read(relative, false, maxPayload); }
            catch (...) { readMs = elapsed(phase); throw; }
            readMs = elapsed(phase);
            reader->trimReadCache(64 * 1024 * 1024);
            respond({{"id", id}, {"ok", true}, {"generation", generation}, {"timings", timings()}}, bytes);
        } catch (const std::exception& error) {
            if (reader) reader->trimReadCache(64 * 1024 * 1024);
            std::string message = error.what();
            const bool missing = message.rfind("Game data does not contain ", 0) == 0
                || message.rfind("Game data marks deleted: ", 0) == 0;
            if (message.size() > 4096) {
                size_t limit = 4096;
                while (limit && (static_cast<unsigned char>(message[limit]) & 0xc0) == 0x80) --limit;
                message.resize(limit);
            }
            respond({{"id", id}, {"ok", false}, {"timings", timings()}, {"error", {{"code", missing ? "not_found" : message.rfind("Not a directory:", 0) == 0 ? "not_directory" : "request_failed"}, {"message", message}}}});
        }
    }
}
