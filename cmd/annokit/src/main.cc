#include "modloader/engine.h"
#include "game_data.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace modloader {
const Engine& forGame(const std::string& game) {
    if (game == "1800") return modloader7();
    if (game == "117") return modloader8();
    throw std::runtime_error("Unsupported game '" + game + "'; expected 1800 or 117");
}
}

namespace {
using nlohmann::json;
void help(const std::string& command = "") {
    if (command.empty()) {
        std::cout << "annokit: Anno modding tools\n"
            "  annokit patch|diff <1800|117> <target> <patch> [options]\n"
            "  annokit show <1800|117> <target> <GUID> [-o file]\n"
            "  annokit index <1800|117> --source <source> -o <directory|-> [--cache directory]\n"
            "  annokit list --source <source> [--filter glob] [--json]\n"
            "  annokit read --source <source> <game-relative-path>\n"
            "  annokit extract --source <source> -o directory [--filter glob]\n"
            "Sources: one RDA, a game directory, or extracted game data.\n"
            "Use annokit <command> --help for options.\n"
            "  --version       Tool and embedded engine/parser versions\n"
            "  --capabilities  Machine-readable supported games and commands\n";
    } else if (command == "patch" || command == "diff") {
        std::cout << "annokit " << command << " <1800|117> <target> <patch> [options]\n"
            "  -m, --mod directory       Mod root (repeatable; default: working directory)\n"
            "  -p, --prepatch directory  Apply prerequisite mod first (repeatable, ordered)\n"
            "  -o, --output file         Output (patch default: patched.<target extension>; diff: stdout)\n"
            "  --stdin                   Read the named patch from stdin\n"
            "  -i, --stdin-path path     Read this mod-relative patch/include from stdin\n"
            "  -s, --no-output           Apply without writing (patch only)\n"
            "  -v, --verbose             Debug diagnostics and timings\n";
    } else if (command == "show") {
        std::cout << "annokit show <1800|117> <target> <GUID> [-o file]\n";
    } else if (command == "index") {
        std::cout << "annokit index <1800|117> --source <source> -o <directory|-> [--cache directory]\n"
            "Combined assets, resolved vanilla templates, metadata and English texts.\n";
    } else if (command == "list") {
        std::cout << "annokit list --source <source> [--filter glob ...] [--json]\n";
    } else if (command == "read") {
        std::cout << "annokit read --source <source> <game-relative-path>\nBinary content is written to stdout.\n";
    } else if (command == "extract") {
        std::cout << "annokit extract --source <source> -o directory [--filter glob ...]\n";
    } else throw std::runtime_error("Unknown command '" + command + "'");
}

int execute(int argc, const char** argv) {
    if (argc < 2) { help(); return 0; }
    const std::string command = argv[1];
    if (command == "--help" || command == "-h") {
        if (argc != 2) throw std::runtime_error("Unexpected arguments after --help");
        help(); return 0;
    }
    if (command == "--version" || command == "--capabilities") {
        if (argc != 2) throw std::runtime_error("Unexpected arguments after " + command);
        if (command == "--version") {
            std::cout << "annokit 1.0.0\n";
            for (auto engine : {&modloader::modloader7(), &modloader::modloader8()})
                std::cout << "Anno " << engine->game << ": loader " << engine->loaderVersion
                    << ", pugixml " << engine->parserVersion << '\n';
        } else {
            const json gameCommands = {"patch", "diff", "show", "index"};
            std::cout << json{{"tool", "annokit"}, {"version", "1.0.0"}, {"gameDataVersion", 2},
                {"games", {{"1800", {{"commands", gameCommands}}}, {"117", {{"commands", gameCommands}}}}},
                {"commands", {"patch", "diff", "show", "index", "list", "read", "extract"}}}.dump() << '\n';
        }
        return 0;
    }
    // Only a standalone help argument is special; filenames/option values may contain --help.
    if (argc == 3 && (std::string(argv[2]) == "--help" || std::string(argv[2]) == "-h")) {
        help(command); return 0;
    }
    const bool patch = command == "patch" || command == "diff" || command == "show";
    const bool data = command == "index" || command == "list" || command == "read" || command == "extract";
    if (!patch && !data) throw std::runtime_error("Unknown command '" + command + "'");
    int start = 2;
    std::string game;
    if (patch || command == "index") {
        if (argc <= start) throw std::runtime_error("Specify game: 1800 or 117");
        game = argv[start++];
        modloader::forGame(game); // Validate before any I/O.
    }
    if (data) {
        return gameDataCommand(command, game, argc - start, argv + start);
    }
    modloader::Request request;
    request.command = command == "show" ? modloader::Action::Show :
        command == "diff" ? modloader::Action::Diff : modloader::Action::Patch;
    std::vector<std::string> positional;
    std::set<std::string> supplied;
    bool stdinMain = false, literal = false;
    for (int i = start; i < argc; ++i) {
        std::string arg = argv[i];
        auto value = [&]() -> std::string {
            if (++i >= argc) throw std::runtime_error("Missing value for " + arg);
            return argv[i];
        };
        auto once = [&](const std::string& name) {
            if (!supplied.insert(name).second) throw std::runtime_error("Duplicate " + name);
        };
        if (literal) positional.push_back(arg);
        else if (arg == "--") literal = true;
        else if (arg == "-o" || arg == "--output") { once("output"); request.outputFile = std::filesystem::u8path(value()); }
        else if (arg == "-m" || arg == "--mod") {
            if (command == "show") throw std::runtime_error("--mod is only valid for patch/diff");
            request.modPaths.push_back(std::filesystem::u8path(value()));
        } else if (arg == "-p" || arg == "--prepatch") {
            if (command == "show") throw std::runtime_error("--prepatch is only valid for patch/diff");
            request.prepatchPaths.push_back(std::filesystem::u8path(value()));
        } else if (arg == "--stdin" || arg == "-i" || arg == "--stdin-path") {
            if (command == "show") throw std::runtime_error("stdin is only valid for patch/diff");
            once("stdin"); request.useStdin = true;
            if (arg == "--stdin") stdinMain = true;
            else request.stdinPath = std::filesystem::u8path(value());
        } else if (arg == "-s" || arg == "--no-output") {
            if (command != "patch") throw std::runtime_error("--no-output is only valid for patch");
            once("no-output"); request.skipOutput = true;
        } else if (arg == "-v" || arg == "--verbose") request.verbose = true;
        else if (!arg.empty() && arg[0] == '-') throw std::runtime_error("Unknown option '" + arg + "'");
        else positional.push_back(arg);
    }
    if (positional.size() != 2) throw std::runtime_error("Specify target and " + std::string(command == "show" ? "GUID" : "patch file"));
    if (request.skipOutput && !request.outputFile.empty()) throw std::runtime_error("--no-output and --output cannot be combined");
    request.targetPath = std::filesystem::u8path(positional[0]);
    request.patchPath = std::filesystem::u8path(positional[1]);
    if (command == "show" && positional[1].find_first_not_of("0123456789") != std::string::npos)
        throw std::runtime_error("GUID must contain only digits");
    if (request.modPaths.empty()) request.modPaths.push_back(std::filesystem::current_path());
    if (stdinMain) request.stdinPath = std::filesystem::absolute(request.patchPath).lexically_relative(std::filesystem::absolute(request.modPaths.front()));
    if (request.stdinPath.is_absolute()) request.stdinPath = request.stdinPath.lexically_relative(std::filesystem::absolute(request.modPaths.front()));
    if (command == "patch" && request.outputFile.empty()) request.outputFile = "patched" + request.targetPath.extension().string();
    std::string content;
    if (request.useStdin) content.assign(std::istreambuf_iterator<char>(std::cin), {});
    std::ofstream output;
    std::ostream* out = &std::cout;
    if (command != "patch" && !request.outputFile.empty()) {
        output.open(request.outputFile, std::ios::binary);
        if (!output) throw std::runtime_error("Cannot write " + request.outputFile.u8string());
        out = &output;
    }
    return modloader::forGame(game).execute(request, content, *out);
}
}
int main(int argc, const char** argv) {
    try { return execute(argc, argv); }
    catch (const std::exception& error) {
        std::cerr << "annokit: " << error.what() << '\n';
        return 1;
    }
}
