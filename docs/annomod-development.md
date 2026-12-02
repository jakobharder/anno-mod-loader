# Build annomod

```sh
git submodule update --init --recursive
bazel build //cmd/annomod:annomod -c opt
bazel test //tests/xml/... //tests/xml7/... //cmd/annomod/... //release/... //tools/... -c opt --test_output=errors
```

Windows requires Visual Studio C++ tools and Bazelisk. On Linux, add
`--noworkspace_rc --bazelrc=.linux.bazelrc` immediately after `bazel`.

Without Bazel on macOS/Linux (C++20 compilers with `std::format` support and
system zlib headers required; use GCC 13 or newer on Linux):

```sh
python3 tools/build_annomod.py --output /tmp/annomod
```

macOS builds require macOS 13.3 or newer for libc++'s floating-point formatting.
`--fast-float-include <pinned-fast_float>/include` optionally supplies the legacy
FileDB float parser; VSCode's native build recipe supplies its pinned fast_float
automatically.

From the sibling `vscode-anno` checkout:

```sh
npm run tools:build -- --only annomod --annomod-source ../anno-mod-loader
npm run compile
```

Library targets: `//libs/xmlops7` and `//libs/xmlops8`. Their only dependencies
are the matching parser and logging. Consumers must compile with the matching
private `pugi=pugi7` or `pugi=pugi8` definition and include path. Never include
both parser versions in one translation unit. Adapters live under
`cmd/annomod/modloader7`, `modloader8` and `modloader2070`; their public interface
has no parser types. Anno 2070 shares unchanged xmlops8 and pugixml with 117;
its runtime and CLI use `libs/loader2070`.

Package only the host executable for local use:

```sh
python3 release/package.py --binary /tmp/annomod --output /tmp/annomod.zip
```

Set the tool version in `cmd/annomod/src/version.h`, then tag `v<version>`
(e.g. `v3.0.0-alpha.1`). The release workflow builds all platforms and creates a
draft. Embedded loader versions remain independent.

Published releases contain one tools bundle and checksum per platform.
The tools bundle reuses converter releases pinned by URL and SHA-256 in
`release/tools.lock.json`; no Rust or converter compilation is needed:

```sh
python3 tools/fetch_converters.py --output build/converters --cache build/converter-cache
python3 release/bundle.py --annomod /tmp/annomod --converters build/converters --release-tag v3.0.0-alpha.1 --output /tmp/annomod-tools.zip
```

Pass `--extra-license <fast_float>/LICENSE-MIT` when packaging a macOS build
using the compatibility header. Release CI verifies the extracted tools with
real model and texture conversions.

Tooling FC conversion lives in `//libs/annocodec`, with no dependency from
xmlops or the game loader. Its CF7 format includes the length prefix used by
AnnoFCConverter; frozen xmlops uses a different internal text representation.
Do not route patch/diff through this codec or synchronize changes into xmlops.
Run `python3 cmd/annomod/tests/fc_test.py /path/to/annomod` for conversion,
validation and frozen-engine interoperability tests.

The tooling RDP codec also lives in `//libs/annocodec`. It uses RDP-specific
integer widths and leaves the frozen xmlops implementations unchanged.
Run `python3 cmd/annomod/tests/rdp_test.py /path/to/annomod` for compatibility
with the legacy FileDBReader fixture, abbreviated closing tags, malformed
payload rejection and output preservation.

## Anno 2070 DLL

Run from the repository root in an x64 Visual Studio developer shell:

```sh
bazel build //cmd/loader2070:version.dll -c opt
bazel test //cmd/loader2070/... //libs/loader2070/tests/... //cmd/annomod:anno2070-tests -c opt
```

Package the DLL separately from annomod:

```sh
python cmd/loader2070/scripts/check-pe.py bazel-bin/cmd/loader2070/version.dll
python cmd/loader2070/scripts/package_runtime.py --binary bazel-bin/cmd/loader2070/version.dll --minhook-license "$(bazel info output_base)/external/minhook/LICENSE.txt"
```

Test the integrated DLL in-game with the warehouse example at
`cmd/loader2070/examples/01-warehouse-storage`.
