#include "modloader/engine.h"
#include "game_data.h"
#include "serve.h"
#include "rda.h"
#include <algorithm>
#include <cctype>
#include "output.h"
#include "fc_command.h"
#include "version.h"
#include "build_command.h"
#include "check_command.h"
#include <memory>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
const modloader::Engine& forGame(const std::string& game) {
    if (game == "1800") return modloader::modloader7();
    if (game == "117") return modloader::modloader8();
    if (game == "2070") return modloader::modloader2070();
    throw std::runtime_error("Unsupported game '" + game + "'; expected 1800, 117 or 2070");
}

using nlohmann::json;
void help(const std::string& command = "") {
    if (command.empty()) {
        std::cout << "Annomod CLI\n"
            "  annomod build <mod-folder|modinfo.json|glob>... [-o directory] [options]\n"
            "  annomod check <mod-folder|modinfo.json>... [--rda path] [--json]\n"
            "  annomod rdp --decode|--encode <input> [-o file] [--overwrite]\n"
            "  annomod fc --decode|--encode <input> [-o file] [--overwrite]\n"
            "  annomod patch|diff <1800|117|2070> <target> <patch> [options]\n"
            "  annomod show <1800|117|2070> <target> <GUID> [-o file] [--rda path]\n"
            "  annomod index <1800|117> <source> -o <directory|-> [--cache directory]\n"
            "  annomod list <source> [--filter glob] [--json]\n"
            "  annomod read <source> <game-relative-path>\n"
            "  annomod serve --stdio --source <source>\n"
            "  annomod extract <source> -o directory [--filter glob] [--force]\n"
            "Sources: one RDA, a game directory, or extracted game data.\n"
            "Use annomod <command> --help for options.\n"
            "  --version       Tool version and embedded loader/parser versions\n"
            "  --capabilities  Machine-readable tool version, supported games and commands\n";
    } else if (command == "check") {
        std::cout << "annomod check <mod-folder|modinfo.json>... [options]\n"
            "  --rda path              Game installation, RDA or extracted data; enables patch execution\n"
            "  --game 1800|117|2070     Require metadata to match this game\n"
            "  --mods directory        Search for required mods (repeatable)\n"
            "  --nested none|author|all Include nested mods (default: all)\n"
            "  --no-guidranges         Use built-in GUID ranges without downloading updates\n"
            "  --json                  Versioned diagnostics and coverage report on stdout\n"
            "  --warnings-as-errors    Fail for warnings as well as errors\n"
            "Writes diagnostics only; no patched files, conversions, caches or packages.\n";
    } else if (command == "build") {
        std::cout << "annomod build <mod-folder|modinfo.json|glob>... [options]\n"
            "  -o, --output directory   Mods destination root (default: ./out)\n"
            "  --package filename-template  ZIP per selected mod under --output; {id}, {name}, {version}\n"
            "                             Requires README.md notes for the mod's Version\n"
            "  --allow-empty           Succeed without outputs when input globs match no mods\n"
            "  --list-inputs           Print resolved metadata paths as JSON without building\n"
            "  --rda directory          Extracted game data; default: each mod's .vanilla\n"
            "  --rdm4 executable        Model converter (default: sibling rdm4-bin)\n"
            "  --annotex executable     Texture encoder (default: sibling annotex)\n"
            "  --no-guidranges          Use built-in GUID ranges without downloading updates\n"
            "  --no-checks              Skip build quality checks\n"
            "  --force                  Rebuild even when cached inputs/outputs match\n"
            "  --refresh-assets         Append deployment cache-refresh comment\n"
            "  --cancel-file path       Stop before publication when this file exists\n"
            "Quote globs to expand them consistently on every platform.\n"
            "Development.DeployPath (or legacy out) uses ${annoMods} for --output.\n";
    } else if (command == "patch" || command == "diff") {
        std::cout << "annomod " << command << " <1800|117|2070> <target> <patch> [options]\n"
            "  --rda path               Read target from RDA/game/extracted source (--source alias)\n"
            "  -m, --mod directory       Mod root (repeatable; default: working directory)\n"
            "  -p, --prepatch directory  Apply prerequisite mod first (repeatable, ordered)\n"
            "  -o, --output file         Output (patch default: patched.<target extension>; diff: stdout)\n"
            "  --stdin                   Read the named patch from stdin\n"
            "  -i, --stdin-path path     Read this mod-relative patch/include from stdin\n"
            "  -s, --no-output           Apply without writing (patch only)\n"
            "  -v, --verbose             Debug diagnostics and timings\n";
    } else if (command == "fc") {
        std::cout << "annomod fc --decode|--encode <input> [-o file] [--overwrite]\n"
            "  -r, --decode    FC to AnnoFCConverter-compatible CF7\n"
            "  -w, --encode    CF7 to FC; preserves IDs\n"
            "  -y, --overwrite Replace existing output (never the input)\n";
    } else if (command == "rdp") {
        std::cout << "annomod rdp --decode|--encode <input> [-o file] [--overwrite]\n"
            "  Typed RDP particle arrays to/from raw .rdp.xml (simplification is handled by the editor).\n";
    } else if (command == "show") {
        std::cout << "annomod show <1800|117|2070> <target> <GUID> [-o file] [--rda path]\n";
    } else if (command == "index") {
        std::cout << "annomod index <1800|117> <source> -o <directory|-> [--cache directory]\n"
            "Combined assets, resolved vanilla templates, metadata and English texts.\n";
    } else if (command == "list") {
        std::cout << "annomod list <source> [--filter glob ...] [--json]\n";
    } else if (command == "serve") {
        std::cout << "annomod serve --stdio --source <source>\nPersistent framed archive reads for editor clients.\n";
    } else if (command == "read") {
        std::cout << "annomod read <source> <game-relative-path>\nBinary content is written to stdout.\n";
    } else if (command == "extract") {
        std::cout << "annomod extract <source> -o directory [--filter glob ...] [--force]\n"
            "  --force  Rewrite all selected files, ignoring saved extraction state.\n";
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
            std::cout << "annomod " << annomod::version << '\n';
            for (auto engine : {&modloader::modloader7(), &modloader::modloader8(), &modloader::modloader2070()})
                std::cout << "Anno " << engine->game << ": loader " << engine->loaderVersion
                    << ", pugixml " << engine->parserVersion << '\n';
        } else {
            const json gameCommands = {"patch", "diff", "show", "index", "build", "check"};
            std::cout << json{{"tool", "annomod"}, {"version", annomod::version}, {"serveVersion", 1}, {"targetVersion", 1}, {"gameDataVersion", 2}, {"fcVersion", 1}, {"rdpVersion", 1}, {"buildVersion", 1}, {"buildZipVersion", 1}, {"checkVersion", 1},
                {"games", {{"1800", {{"commands", gameCommands}}}, {"117", {{"commands", gameCommands}}}, {"2070", {{"commands", {"patch", "diff", "show", "build", "check"}}}}}},
                {"commands", {"patch", "diff", "show", "index", "list", "read", "extract", "fc", "rdp", "build", "check", "serve"}}}.dump() << '\n';
        }
        return 0;
    }
    // Only a standalone help argument is special; filenames/option values may contain --help.
    if (argc == 3 && (std::string(argv[2]) == "--help" || std::string(argv[2]) == "-h")) {
        help(command); return 0;
    }
    if (command == "serve") return serveCommand(argc - 2, argv + 2);
    if (command == "rdp") return rdpCommand(argc - 2, argv + 2);
    if (command == "check") return checkCommand(argc - 2, argv + 2);
    if (command == "build") return buildCommand(argc - 2, argv + 2);
    if (command == "fc") return fcCommand(argc - 2, argv + 2);
    const bool patch = command == "patch" || command == "diff" || command == "show";
    const bool data = command == "index" || command == "list" || command == "read" || command == "extract";
    if (!patch && !data) throw std::runtime_error("Unknown command '" + command + "'");
    int start = 2;
    std::string game;
    if (patch || command == "index") {
        if (argc <= start) throw std::runtime_error("Specify game: 1800, 117 or 2070");
        game = argv[start++];
        forGame(game); // Validate before any I/O.
    }
    if (command == "index" && game == "2070") throw std::runtime_error("Anno 2070 metadata indexing is not available yet");
    if (data) {
        return gameDataCommand(command, game, argc - start, argv + start);
    }
    modloader::Request request;
    request.command = command == "show" ? modloader::Action::Show :
        command == "diff" ? modloader::Action::Diff : modloader::Action::Patch;
    std::filesystem::path source;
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
        else if (arg == "--rda" || arg == "--source") { once("rda"); source = std::filesystem::u8path(value()); }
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
    // Recognize the archive delimiter before treating the target as a native path.
    // In particular, the drive colon in C:\games\data.rda:member is not a delimiter.
    auto target = positional[0], folded = target;
    std::transform(folded.begin(), folded.end(), folded.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    const auto delimiter = folded.find(".rda:");
    if (delimiter != std::string::npos) {
        if (!source.empty()) throw std::runtime_error("Use either --rda or an archive-qualified target");
        source = std::filesystem::u8path(target.substr(0, delimiter + 4));
        target = target.substr(delimiter + 5);
        if (!std::filesystem::is_regular_file(source)) throw std::runtime_error("Cannot read archive " + source.u8string());
    }
    request.targetPath = std::filesystem::u8path(source.empty() ? target : gamedata::safePath(target));
    if (!source.empty()) {
        request.readTarget = [source, target] { return gamedata::Source(source).read(target); };
    }
    request.patchPath = std::filesystem::u8path(positional[1]);
    if (command == "show" && (positional[1].empty() || positional[1].find_first_not_of("0123456789") != std::string::npos))
        throw std::runtime_error("GUID must contain only digits");
    if (request.modPaths.empty()) request.modPaths.push_back(std::filesystem::current_path());
    if (stdinMain) request.stdinPath = std::filesystem::absolute(request.patchPath).lexically_relative(std::filesystem::absolute(request.modPaths.front()));
    if (request.stdinPath.is_absolute()) request.stdinPath = request.stdinPath.lexically_relative(std::filesystem::absolute(request.modPaths.front()));
    if (command == "patch" && request.outputFile.empty()) request.outputFile = "patched" + request.targetPath.extension().string();
    std::string content;
    if (request.useStdin) content.assign(std::istreambuf_iterator<char>(std::cin), {});
    if (!request.skipOutput && !request.outputFile.empty()) {
        for (const auto& input : {source.empty() ? request.targetPath : source,
                                 command == "show" ? (source.empty() ? request.targetPath : source) : request.patchPath}) {
            std::error_code error;
            if (std::filesystem::equivalent(request.outputFile, input, error))
                throw std::runtime_error("Output must not overwrite an input file");
        }
    }
    if (!request.skipOutput && !request.outputFile.empty() && std::filesystem::exists(request.outputFile)
        && !source.empty() && std::filesystem::is_directory(source)) {
        // Output may not replace any source entry, including an archive discovered under maindata.
        std::set<std::filesystem::path> inputs;
        for (const auto& input : gamedata::Source(source).inputs()) inputs.insert(input);
        inputs.insert(source / request.targetPath);
        for (const auto& input : inputs) {
            std::error_code error;
            if (std::filesystem::equivalent(request.outputFile, input, error))
                throw std::runtime_error("Output must not overwrite a source file");
        }
    }
    std::unique_ptr<OutputFile> output;
    if (!request.skipOutput && !request.outputFile.empty()) output = std::make_unique<OutputFile>(request.outputFile);
    auto& out = output ? output->stream() : std::cout;
    const int result = forGame(game).execute(request, content, out);
    if (result == 0) {
        if (output) output->commit();
        else if (!out) throw std::runtime_error("Failed to write stdout");
    }
    return result;
}
}
static int runCommand(int argc, const char** argv) {
    try { return execute(argc, argv); }
    catch (const std::exception& error) {
        std::cerr << "annomod: " << error.what() << '\n';
        return 1;
    }
}

#ifdef _WIN32
// The filesystem APIs consume UTF-8 paths; narrow Windows argv uses the active
// ANSI code page and loses non-ASCII filenames before u8path can interpret them.
int wmain(int argc, wchar_t** wideArgv) {
    try {
        std::vector<std::string> arguments;
        for (int i = 0; i < argc; ++i) {
            const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wideArgv[i], -1, nullptr, 0, nullptr, nullptr);
            if (!size) throw std::runtime_error("Cannot convert command-line argument to UTF-8");
            std::string value(static_cast<size_t>(size), '\0');
            if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wideArgv[i], -1, value.data(), size, nullptr, nullptr))
                throw std::runtime_error("Cannot convert command-line argument to UTF-8");
            value.pop_back();
            arguments.push_back(std::move(value));
        }
        std::vector<const char*> argv;
        for (const auto& value : arguments) argv.push_back(value.c_str());
        return runCommand(argc, argv.data());
    } catch (const std::exception& error) {
        std::cerr << "annomod: " << error.what() << '\n';
        return 1;
    }
}
#else
int main(int argc, const char** argv) { return runCommand(argc, argv); }
#endif
