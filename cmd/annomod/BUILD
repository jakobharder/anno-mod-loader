cc_binary(
    name = "annomod",
    linkstatic = True,
    srcs = glob(["src/*.cc", "src/*.h"]),
    local_defines = ["pugi=pugi8"],
    deps = [
        "//libs/modloader:interface",
        "//libs/annocodec",
        "//cmd/annomod/modloader7",
        "//cmd/annomod/modloader8",
        "//third_party:json",
        "@pugixml",
        "@zlib//:zlib",
    ],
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
    srcs = ["tests/rda_test.py"],
    main = "tests/rda_test.py",
    args = ["$(location :annomod)", "1800"],
    data = [":annomod"],
    python_version = "PY3",
)

py_test(
    name = "rda8-tests",
    srcs = ["tests/rda_test.py"],
    main = "tests/rda_test.py",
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
