cc_library(
    name = "xmlops8",
    srcs = glob(["src/**/*.cc"]),
    hdrs = glob(["include/**/*.h", "src/**/*.h"]),
    includes = ["include"],
    local_defines = ["pugi=pugi8"],
    deps = ["//third_party:spdlog", "@pugixml"],
    visibility = ["//visibility:public"],
)
