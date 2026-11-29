cc_library(
    name = "xmlops7",
    srcs = glob(["src/**/*.cc"]),
    hdrs = glob(["include/**/*.h", "src/**/*.h"]),
    includes = ["include"],
    local_defines = ["pugi=pugi7"],
    deps = ["//third_party:spdlog", "//third_party/pugixml7:pugi7"],
    visibility = ["//visibility:public"],
)
