#include <string>
#include "output.h"
#include <random>
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;
OutputFile::OutputFile(const fs::path& destination) : destination_(fs::absolute(destination)) {
    std::random_device random;
    for (int attempt = 0; attempt < 32; ++attempt) {
        auto directory = destination_.parent_path() /
            (".annomod-output-" + std::to_string(random()) + "-" + std::to_string(random()));
        std::error_code error;
        if (fs::create_directory(directory, error)) { directory_ = directory; break; }
        if (error) throw fs::filesystem_error("Cannot create output staging directory", directory, error);
    }
    if (directory_.empty()) throw std::runtime_error("Cannot create output staging directory");
    staging_ = directory_ / "result";
    stream_.open(staging_, std::ios::binary);
    if (!stream_) {
        std::error_code ignored;
        fs::remove_all(directory_, ignored);
        throw std::runtime_error("Cannot write " + destination_.u8string());
    }
}
OutputFile::~OutputFile() {
    stream_.close();
    std::error_code ignored;
    fs::remove_all(directory_, ignored);
}
void OutputFile::commit() {
    stream_.flush();
    if (!stream_) throw std::runtime_error("Failed to write " + destination_.u8string());
    stream_.close();
    if (!stream_) throw std::runtime_error("Failed to close " + destination_.u8string());
#ifdef _WIN32
    if (!MoveFileExW(staging_.c_str(), destination_.c_str(), MOVEFILE_REPLACE_EXISTING))
        throw fs::filesystem_error("Cannot publish output", destination_,
            std::error_code(GetLastError(), std::system_category()));
#else
    fs::rename(staging_, destination_);
#endif
}
