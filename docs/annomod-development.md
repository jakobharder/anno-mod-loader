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
`examples/2070/01-warehouse-storage`.

## Mod Builds

`annomod build` defaults to `out` and caches conversions in `.modcache`; use `--force` to rebuild.
`--rda` supplies extracted game data, defaulting to each mod's `.vanilla` folder.
Local or URL dependencies in `Development.Bundle` (legacy `bundle`) are bundled.
`--refresh-assets` adds a game-cache refresh timestamp when deploying.
`--allow-empty` skips unmatched globs; `--list-inputs` lists metadata paths as JSON without building.

## Archive Sources

Patch, diff and show targets may use `archive.rda:game-relative/path` references.
Do not combine an archive-qualified target with `--rda`.
`--source` remains an alias for `--rda` in these commands.

The native game-data commands read RDA 2.0 and 2.2 archives, including compressed,
encrypted and memory-resident blocks. `extract`, `list`, `read` and `index` take
a positional source: a single `.rda`, a folder of archives, a game installation
containing `maindata/`, or extracted data with `data/` at its root. `index` takes
the game version before the source. `--source` and `--rda` remain source aliases.
No extraction is needed before indexing.

`list` reads archive directories without decompressing file contents. Paths use
forward slashes; `--json` adds uncompressed sizes and source archive paths.
A folder represents the effective tree. If `file_h.db` or `file.db` is present beside
the archives, its archive order and per-file deletion flags take precedence. Missing
archives are skipped; unlisted archives follow the database entries in natural order.
An invalid database fails the command rather than silently ignoring deletion flags.
Without a database, higher numbered archives override lower ones per file.
When `config.rda` or numbered `zz_patchfiles_*.rda` archives are
present, only these archives supply Anno 117's `data/base/config/` namespace.
Other folders merge all archives generically. `list`, `read`, `extract` and `index`
use the same selection policy. Single archives always expose their own files.

`--filter` is repeatable for `list` and `extract`; filters are combined with OR.
Globs match the complete path without case sensitivity: `*` matches within a
segment, `?` matches one character, and `**` spans directories. Without filters,
all files are included. Extraction preserves game-relative paths and overwrites
matching destination files and removes matching files marked deleted in the database.
Other destination files are preserved. Empty matches return an error. Unsafe archive paths
and symlinks below the extraction destination are rejected.

The database participates in source signatures and input-overwrite protection.
Nested-container database entries (`container|member`) are not extracted separately.

`read` accepts exactly one game-relative filename and writes its original bytes
to stdout. Diagnostics go to stderr and errors return a nonzero exit status.

## GUID and Template Database

`index` reads the winning `assets.xml`, `templates.xml`, property definitions,
property defaults and datasets directly into memory in one process. It writes
`database.json` below `-o`; `-o -` writes JSON to stdout instead. It works with
extracted sources too, which makes archive/extracted results comparable.

The version 2 JSON object contains:

- `formatVersion`, `game`, `language: "english"` and `templatesResolved: true`.
- `assets`: GUID, optional name, effective template, base-asset GUID, and serialized
  property names. annomod resolves vanilla template inheritance once, including
  forward references. Cycles and missing bases remain without a template.
  `baseAsset` remains available for inherited property capabilities.
- `metadata`: `templates`, `properties` and `datasets` as `[key, value]` arrays,
  compatible with the extension's serialized metadata Maps. Fields include types,
  reference restrictions, bounds and defaults; inferred fields remain marked as
  incomplete rather than becoming authoritative declarations.
- `texts`: English localization GUID-to-text mappings from `texts_english.xml`,
  when present. These IDs remain separate from asset GUIDs.

There is one index format, always using English localization. VS Code uses the
resolved vanilla templates as a fixed baseline and resolves mod-defined asset
inheritance within the active mod context. Changing a vanilla base through a mod
does not cause the editor to recalculate templates of vanilla descendants.

`--cache <directory>` persists the database and validates source file paths,
sizes and modification times before reuse. Missing, changed or unreadable caches
rebuild; cache write failures do not prevent indexing. Required definition files
must exist; English localization is optional. Individual files and resident
blocks are limited to 4 GiB.

## Conversion Formats

### FC and CF7

CF7 retains AnnoFCConverter's `CDATA[<byte count> <signed int32> ...]`
representation. Counts must match the payload and be divisible by four.
The codec preserves surrounding XML text, whitespace and IDs; it does not run
`$auto` ID repair. FC data is explicitly little-endian. Only FC/CF7 conversion
is provided, not AnnoFCConverter's other game formats.

Conversion uses the tooling-only `libs/annocodec` library. The in-game
`xmlops7` and `xmlops8` readers/writers remain unchanged, and patch/diff continue
to use those frozen implementations and their existing text representation.
`--capabilities` advertises `fcVersion: 1` and the `fc` command.

### RDP

RDP conversion uses the tooling-only `libs/annocodec` library. Binary RDP is an
XML fragment with little-endian, length-prefixed typed arrays and may contain
abbreviated `</>` closing tags. Decoded XML wraps the fragment in `<Content>` and
uses FileDBReader-compatible `CDATA[decimal values]` arrays: unsigned 16-bit
particle start/end frames, signed 16-bit positions, and byte material, rotation,
scale and color values. Other XML metadata is preserved. Array lengths and
integer ranges are validated before creating output.

This command handles raw XML; vscode-anno continues to offer its existing
simplified particle/tick representation. No FileDBReader application or .NET
runtime is needed. `--capabilities` advertises `rdpVersion: 1` and `rdp`.
Without `-o`, decoding appends `.xml`; encoding removes `.xml` from `.rdp.xml`
or replaces the extension with `.rdp`. The FC command's aliases and overwrite
protections apply here as well.
