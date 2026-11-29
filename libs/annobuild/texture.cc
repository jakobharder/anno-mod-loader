#include "build.h"

#include <algorithm>
#include <stdexcept>

namespace annobuild {
namespace {
bool endsWith(const std::string& value, const std::string& suffix) {
    return value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}
}

void convertTexture(Context& context, const std::vector<fs::path>& files, const Json& options) {
    if (files.empty()) return;
    const auto tool = context.tool("annotex");
    const auto changePath = fs::u8path(options.value("changePath", "")).lexically_normal();
    if (changePath.is_absolute() || changePath.has_root_name()) throw std::runtime_error("changePath must be relative");
    for (const auto& part : changePath)
        if (part == "..") throw std::runtime_error("changePath must not escape the output directory");
    const auto lods = std::max(0, std::min(9, options.value("lods", 3)));
    for (const auto& file : files) {
        context.log("  => " + file.generic_u8string());
        const auto source = fs::absolute(context.source / file);
        context.depend(source);
        auto directory = file.parent_path();
        if (directory.filename() != changePath) directory /= changePath;
        const auto targetFolder = fs::absolute(context.output / directory);
        fs::create_directories(targetFolder);
        const auto relative = directory.generic_u8string();
        const bool vanillaIcon = relative == "data/ui" || relative.rfind("data/ui/", 0) == 0;
        const bool icon = options.value("icon", false) && !vanillaIcon && lods > 0;
        runProcess(tool, {source.u8string(), "-f=auto", "-l=" + std::to_string(icon ? 1 : lods)}, targetFolder);
        auto basename = file.stem().u8string();
        if (endsWith(basename, "_rga")) basename = basename.substr(0, basename.size() - 4) + "_norm";
        else if (endsWith(basename, "_r_a+b")) basename = basename.substr(0, basename.size() - 6) + "_metal";
        else if (endsWith(basename, "_r_a")) basename = basename.substr(0, basename.size() - 4) + "_metal";
        for (int lod = 0; lod < std::max(1, lods); ++lod) {
            const auto output = targetFolder / fs::u8path(basename + (lods ? "_" + std::to_string(lod) : "") + ".dds");
            if (icon && lod > 0)
                fs::copy_file(targetFolder / fs::u8path(basename + "_0.dds"), output, fs::copy_options::overwrite_existing);
            if (!fs::is_regular_file(output) || fs::file_size(output) == 0)
                throw std::runtime_error("annotex did not produce " + output.u8string());
            context.log("  <= " + fs::relative(output, context.output).generic_u8string());
        }
    }
}
}
