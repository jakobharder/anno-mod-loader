#include "build_command.h"
#include "libs/annobuild/build.h"
#include <set>
#include <stdexcept>

int buildCommand(int argc, const char** argv) {
    annobuild::Request request;
    bool literal = false; std::set<std::string> supplied;
    for (int i = 0; i < argc; ++i) {
        std::string arg = argv[i];
        auto value = [&](const std::string& name) {
            if (!supplied.insert(name).second) throw std::runtime_error("Duplicate " + name);
            if (++i >= argc || !*argv[i]) throw std::runtime_error("Missing value for " + arg);
            return std::filesystem::u8path(argv[i]);
        };
        if (literal) request.inputs.push_back(arg);
        else if (arg == "--") literal = true;
        else if (arg == "-o" || arg == "--output") request.output = value("output");
        else if (arg == "--anno-rda" || arg == "--rda" || arg == "--source") request.annoRda = value("anno-rda");
        else if (arg == "--rdm4") request.rdm4 = value("rdm4");
        else if (arg == "--annotex") request.annotex = value("annotex");
        else if (arg == "--cancel-file") request.cancelFile = value("cancel-file");
        else if (arg == "--package") request.packageTemplate = value("package").u8string();
        else if (arg == "--force") request.force = true;
        else if (arg == "--allow-empty") request.allowEmpty = true;
        else if (arg == "--list-inputs") request.listInputs = true;
        else if (arg == "--refresh-assets") request.refreshAssets = true;
        else if (!arg.empty() && arg[0] == '-') throw std::runtime_error("Unknown build option: " + arg);
        else request.inputs.push_back(arg);
    }
    annobuild::build(request); return 0;
}
