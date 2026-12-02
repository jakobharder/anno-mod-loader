cc_library(
    name = "minhook",
    srcs = ["src/buffer.c", "src/hook.c", "src/trampoline.c", "src/hde/hde64.c"],
    hdrs = glob(["include/*.h", "src/**/*.h"]),
    includes = ["include"],
    visibility = ["//visibility:public"],
)
exports_files(["LICENSE.txt"])
