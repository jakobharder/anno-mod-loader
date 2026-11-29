# Pinned libyaml, tooling only. No dependency from the in-game engines.
cc_library(
    name = "libyaml",
    srcs = glob(["src/*.c"]),
    hdrs = ["include/yaml.h", "include/config.h", "src/yaml_private.h"],
    includes = ["include"],
    defines = ["YAML_DECLARE_STATIC"],
    local_defines = ["HAVE_CONFIG_H=1"],
    visibility = ["//visibility:public"],
)
