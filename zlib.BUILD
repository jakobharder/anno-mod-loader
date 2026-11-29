package(default_visibility = ["//visibility:public"])
cc_library(
    name = "zlib",
    srcs = ["adler32.c", "compress.c", "crc32.c", "deflate.c", "gzclose.c", "gzlib.c", "gzread.c", "gzwrite.c", "infback.c", "inffast.c", "inflate.c", "inftrees.c", "trees.c", "uncompr.c", "zutil.c"],
    hdrs = glob(["*.h"]),
    includes = ["."],
    defines = select({
        "@bazel_tools//src/conditions:windows": [],
        "//conditions:default": ["Z_HAVE_UNISTD_H"],
    }),
)
