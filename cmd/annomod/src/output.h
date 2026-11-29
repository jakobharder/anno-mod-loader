#pragma once
#include <filesystem>
#include <fstream>

// Stream large results to a temporary file. Publish only after execution succeeds.
class OutputFile {
public:
    explicit OutputFile(const std::filesystem::path& destination);
    ~OutputFile();
    OutputFile(const OutputFile&) = delete;
    OutputFile& operator=(const OutputFile&) = delete;
    std::ostream& stream() { return stream_; }
    void commit();
private:
    std::filesystem::path destination_, directory_, staging_;
    std::ofstream stream_;
};
