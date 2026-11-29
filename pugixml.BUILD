cc_library(
    name = "pugixml",
    local_defines = ["pugi=pugi8"],
    srcs = [
        "src/pugixml.cpp",
        "src/pugixml.hpp",
        "src/pugiconfig.hpp"
    ],
    hdrs = glob(
        [
            "src/*.hpp",
        ],
    ),
    includes = [
        "src/",
    ],
    visibility = ["//visibility:public"],
)
