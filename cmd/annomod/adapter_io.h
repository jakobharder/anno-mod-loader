#pragma once
// Private tool helpers: compiled separately against each adapter's parser.
#include "pugixml.hpp"
#include "modloader/engine.h"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/base_sink.h>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace modloader_tools {
class ErrorSink : public spdlog::sinks::base_sink<std::mutex> {
public:
    ErrorSink() { set_level(spdlog::level::err); }
    std::atomic<bool> failed{false};
protected:
    void sink_it_(const spdlog::details::log_msg& message) override {
        if (message.level >= spdlog::level::err) failed = true;
    }
    void flush_() override {}
};
class Diagnostics {
public:
    Diagnostics() : previous_(spdlog::default_logger()), errors_(std::make_shared<ErrorSink>()) {
        auto logger = previous_->clone("annomod");
        logger->sinks().push_back(errors_);
        spdlog::set_default_logger(logger);
    }
    Diagnostics(const Diagnostics&) = delete;
    Diagnostics& operator=(const Diagnostics&) = delete;
    ~Diagnostics() { spdlog::set_default_logger(previous_); }
    bool failed() const { return errors_->failed.load(); }
private:
    std::shared_ptr<spdlog::logger> previous_;
    std::shared_ptr<ErrorSink> errors_;
};

template<class Serializer>
std::shared_ptr<pugi::xml_document> readTarget(const modloader::Request& request) {
    const auto& path = request.targetPath;
    std::vector<char> data;
    if (request.readTarget) data = request.readTarget();
    else {
        if (!std::filesystem::is_regular_file(path)) throw std::runtime_error("Cannot read target " + path.u8string());
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file) throw std::runtime_error("Cannot read target " + path.u8string());
        const auto length = file.tellg();
        if (length < 0 || static_cast<std::uintmax_t>(length) > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max()))
            throw std::runtime_error("Cannot determine target size " + path.u8string());
        data.resize(static_cast<size_t>(length));
        file.seekg(0);
        if (!file.read(data.data(), static_cast<std::streamsize>(data.size())))
            throw std::runtime_error("Cannot read target " + path.u8string());
    }
    if (path.filename() == "export.bin" || path.extension() == ".fc") {
        auto document = Serializer::read(data.data(), data.size(), path);
        if (!document) throw std::runtime_error("Cannot decode target " + path.u8string());
        return document;
    }
    auto document = std::make_shared<pugi::xml_document>();
    const auto result = document->load_buffer(data.data(), data.size());
    if (!result) throw std::runtime_error("Invalid XML target " + path.u8string() + ": " + result.description());
    return document;
}

template<int Version>
const char* parserVersion() {
    static const std::string version = std::to_string(Version / 1000) + "." +
        std::to_string(Version / 10 % 100) + (Version % 10 ? "." + std::to_string(Version % 10) : "");
    return version.c_str();
}
}
