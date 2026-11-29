#include "fc_command.h"
#include "libs/annocodec/fc.h"
#include "libs/annocodec/rdp.h"
#include "output.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

static int codecCommand(int argc, const char** argv, bool rdp) {
    namespace fs = std::filesystem;
    bool encode = false, mode = false, overwrite = false, literal = false;
    fs::path input, output;
    for (int i = 0; i < argc; ++i) {
        std::string arg = argv[i];
        if (!literal && arg == "--") literal = true;
        else if (!literal && (arg == "-r" || arg == "--decode" || arg == "-w" || arg == "--encode")) {
            if (mode) throw std::runtime_error("Specify exactly one of --decode or --encode");
            mode = true; encode = arg == "-w" || arg == "--encode";
        } else if (!literal && (arg == "-o" || arg == "--output")) {
            if (!output.empty()) throw std::runtime_error("Duplicate output");
            if (++i == argc) throw std::runtime_error("Missing output filename");
            output = fs::u8path(argv[i]);
        } else if (!literal && (arg == "-y" || arg == "--overwrite")) overwrite = true;
        else if (!literal && !arg.empty() && arg[0] == '-') throw std::runtime_error(std::string("Unknown ") + (rdp ? "RDP" : "FC") + " option '" + arg + "'");
        else {
            if (!input.empty()) throw std::runtime_error("Specify exactly one input file");
            input = fs::u8path(arg);
        }
    }
    if (!mode || input.empty()) throw std::runtime_error("Specify --decode or --encode and an input file");
    if (output.empty()) {
        output = input;
        if (!rdp) output.replace_extension(encode ? ".fc" : ".cf7");
        else if (!encode) output += ".xml";
        else if (input.extension() == ".xml" && input.stem().extension() == ".rdp") output.replace_extension();
        else output.replace_extension(".rdp");
    }
    std::error_code error;
    if (fs::equivalent(input, output, error)) throw std::runtime_error("Output must not overwrite an input file");
    if (!overwrite && fs::exists(output)) throw std::runtime_error("Output already exists; use --overwrite");
    std::ifstream file(input, std::ios::binary);
    if (!file) throw std::runtime_error("Cannot read " + input.u8string());
    std::string source(std::istreambuf_iterator<char>{file}, {});
    if (file.bad()) throw std::runtime_error("Failed to read " + input.u8string());
    const auto converted = rdp ? (encode ? annocodec::encodeRdp(source) : annocodec::decodeRdp(source))
        : (encode ? annocodec::encodeFc(source) : annocodec::decodeFc(source));
    OutputFile destination(output);
    destination.stream().write(converted.data(), static_cast<std::streamsize>(converted.size()));
    destination.commit();
    return 0;
}

int fcCommand(int argc, const char** argv) { return codecCommand(argc, argv, false); }
int rdpCommand(int argc, const char** argv) { return codecCommand(argc, argv, true); }
