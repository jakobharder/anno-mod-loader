cc_binary(
    name = "annomod",
    linkstatic = True,
    additional_linker_inputs = select({
        "@bazel_tools//src/conditions:windows": ["annomod.manifest"],
        "//conditions:default": [],
    }),
    linkopts = select({
        "@bazel_tools//src/conditions:windows": [
            "/MANIFEST:EMBED",
            "/MANIFESTINPUT:$(location annomod.manifest)",
        ],
        "//conditions:default": [],
    }),
    srcs = glob(["src/*.cc", "src/*.h"]) + [":check-data"],
    local_defines = ["pugi=pugi8"],
    deps = [
        "//libs/modloader:interface",
        "//libs/annocodec",
        "//libs/annobuild",
        "//cmd/annomod/modloader7",
        "//cmd/annomod/modloader8",
        "//cmd/annomod/modloader2070",
        "//third_party:json",
        "@pugixml",
        "@zlib//:zlib",
    ],
)

py_test(
    name = "anno2070-tests",
    srcs = ["tests/anno2070_test.py", "tests/rda_fixture.py"],
    main = "tests/anno2070_test.py",
    imports = ["tests"],
    args = ["$(location :annomod)"],
    data = [":annomod"],
    python_version = "PY3",
)

py_test(
    name = "build-tests",
    srcs = ["tests/build_test.py"],
    main = "tests/build_test.py",
    args = ["$(location :annomod)"],
    data = [":annomod"],
    python_version = "PY3",
)

py_test(
    name = "build-zip-tests",
    srcs = ["tests/build_zip_test.py"],
    main = "tests/build_zip_test.py",
    args = ["$(location :annomod)"],
    data = [":annomod"],
    python_version = "PY3",
)

py_test(
    name = "build-glob-tests",
    srcs = ["tests/build_glob_test.py"],
    main = "tests/build_glob_test.py",
    args = ["$(location :annomod)"],
    data = [":annomod"],
    python_version = "PY3",
)

py_test(
    name = "build-cfg-tests",
    srcs = ["tests/build_cfg_test.py"],
    main = "tests/build_cfg_test.py",
    args = ["$(location :annomod)"],
    data = [":annomod"],
    python_version = "PY3",
)

py_test(
    name = "prepatch-tests",
    srcs = ["tests/prepatch_test.py"],
    main = "tests/prepatch_test.py",
    args = ["$(location :annomod)"],
    data = [":annomod"],
    python_version = "PY3",
)

py_test(
    name = "defaults-tests",
    srcs = ["tests/defaults_test.py"],
    main = "tests/defaults_test.py",
    args = ["$(location :annomod)"],
    data = [":annomod"],
    python_version = "PY3",
)

py_test(
    name = "rda7-tests",
    srcs = ["tests/rda_test.py", "tests/rda_fixture.py"],
    main = "tests/rda_test.py",
    imports = ["tests"],
    args = ["$(location :annomod)", "1800"],
    data = [":annomod"],
    python_version = "PY3",
)

py_test(
    name = "rda8-tests",
    srcs = ["tests/rda_test.py", "tests/rda_fixture.py"],
    main = "tests/rda_test.py",
    imports = ["tests"],
    args = ["$(location :annomod)", "117"],
    data = [":annomod"],
    python_version = "PY3",
)

py_test(
    name = "cli-tests",
    srcs = ["tests/cli_test.py"],
    main = "tests/cli_test.py",
    args = ["$(location :annomod)"],
    data = [":annomod"],
    python_version = "PY3",
)

# Shared headers compile inside each adapter with its matching parser context.
filegroup(
    name = "adapter_io",
    srcs = ["adapter_io.h"],
    visibility = ["//cmd/annomod:__subpackages__"],
)

py_test(
    name = "fc-tests",
    srcs = ["tests/fc_test.py"],
    main = "tests/fc_test.py",
    args = ["$(location :annomod)"],
    data = [":annomod"] + glob(["tests/data/*"]),
    python_version = "PY3",
)

py_test(
    name = "rdp-tests",
    srcs = ["tests/rdp_test.py"],
    main = "tests/rdp_test.py",
    args = ["$(location :annomod)"],
    data = [":annomod"] + glob(["tests/data/legacy.rdp*"]),
    python_version = "PY3",
)

py_test(
    name = "archive-target-tests",
    srcs = ["tests/archive_target_test.py", "tests/rda_fixture.py"],
    main = "tests/archive_target_test.py",
    imports = ["tests"],
    args = ["$(location :annomod)"],
    data = [":annomod"] + glob(["tests/data/*"]),
    python_version = "PY3",
)

py_binary(
    name = "embed-check-data",
    srcs = ["embed_check_data.py"],
    main = "embed_check_data.py",
    python_version = "PY3",
)

py_test(
    name = "embed-check-data-tests",
    srcs = ["tests/embed_check_data_test.py"],
    main = "tests/embed_check_data_test.py",
    args = ["$(location :embed-check-data)"],
    data = [":embed-check-data"],
    python_version = "PY3",
)

genrule(
    name = "check-data",
    srcs = glob(["check_data/*.json"]),
    outs = ["check_data.h"],
    tools = [":embed-check-data"],
    cmd = "$(location :embed-check-data) $@ $(SRCS)",
    cmd_bat = "$(location :embed-check-data) $@ $(SRCS)",
)

py_test(
    name = "check-tests",
    srcs = ["tests/check_test.py", "tests/rda_fixture.py"],
    main = "tests/check_test.py",
    imports = ["tests"],
    args = ["$(location :annomod)", "$(location :check-curl-fixture)"],
    data = [":annomod", ":check-curl-fixture", "check_data/1800.json", "check_data/117.json"],
    python_version = "PY3",
)

cc_binary(
    name = "check-curl-fixture",
    srcs = ["tests/curl_fixture.cc"],
)

py_test(
    name = "build-checks-tests",
    srcs = ["tests/build_checks_test.py"],
    main = "tests/build_checks_test.py",
    args = ["$(location :annomod)", "$(location :check-curl-fixture)"],
    data = [":annomod", ":check-curl-fixture", "check_data/1800.json", "check_data/117.json"],
    python_version = "PY3",
)

py_test(
    name = "serve-tests",
    srcs = ["tests/serve_test.py", "tests/rda_fixture.py"],
    main = "tests/serve_test.py",
    imports = ["tests"],
    args = ["$(location :annomod)"],
    data = [":annomod"],
    python_version = "PY3",
)
