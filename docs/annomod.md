# Test Patches with annomod

{{all}}

One executable supports Anno 1800 and Anno 117. Source builds also include Anno 2070.
Download released tools for your platform
from [releases](https://github.com/jakobharder/anno-mod-loader/releases).

```sh
annomod patch 1800 assets.xml my-mod/data/config/export/main/asset/assets.xml -m my-mod -o patched.xml
annomod patch 117 assets.xml my-mod/data/base/config/export/assets.xml -m my-mod -o patched.xml
annomod patch 2070 assets.xml my-mod/data/config/game/assets.xml -m my-mod -o patched.xml
annomod diff 117 assets.xml my-mod/data/base/config/export/assets.xml -m my-mod
annomod show 1800 assets.xml 1000017
```

Patch accepts the selected engine's supported XML and binary target formats.
Diff prints changed assets before and after patching, separated by `##annodiff##`.
Other XML targets show the full document.

Option | Description
--- | ---
`--source path` | Read the target from an RDA, archive folder, game installation or extracted data.
`-m`, `--mod path` | Mod root; repeat for additional include search roots. Default: working directory.
`-p`, `--prepatch path` | Apply prerequisite mods first, in the supplied order.
`-o`, `--output path` | Patch output defaults to `patched` plus the target extension; diff/show default to stdout.
`-s`, `--no-output` | Apply without writing; patch only.
`--stdin` | Read the named patch from stdin.
`-i`, `--stdin-path path` | Read a specific mod-relative patch/include from stdin instead.
`-v`, `--verbose` | Detailed diagnostics and timings.

Targets can be ordinary files or `archive.rda:game-relative/path` references.
Use `--source` with a game-relative target to select the winning patch archive:

```sh
annomod show 1800 "maindata/data33.rda:data/config/export/main/asset/assets.xml" 1000017
annomod diff 117 data/base/config/export/assets.xml my-mod/data/base/config/export/assets.xml --source "/games/Anno 117" -m my-mod
```

Archive contents are read in memory; no extracted target file is written.
Do not combine an archive-qualified target with `--source`.

117 uses modinfo defaults and considers the main mod and explicit prepatch mods
active. It does not read the game's user options or activation list.

2070 accepts UTF-8/UTF-16 XML and one `--mod` include root. Asset-fragment
prepatches use `data/config/game/assets.xml`. Empty ModOps and Groups are valid
no-ops. Metadata indexing is limited to 1800/117.
See [2070 package requirements](anno2070.md#create-mods).

Outputs cannot overwrite inputs; command failures preserve existing output files.
Mod warnings and errors remain in the log and return status 0. Command failures,
such as unreadable targets or output-write failures, return a nonzero status.

Use `annomod --version`, `annomod --capabilities` or `annomod <command> --help`.

To check a whole mod without generating files, use [annomod check](annomod-check.md).

## Build and Deploy Mods

```sh
annomod build "mods/**/modinfo.{json,jsonc}" --output out
annomod build "mods/**/modinfo.json" --output out --package "{name}-{version}.zip"
annomod build "shared/**/modinfo.json" --output out --package "{id}.zip"
```

Inputs may be mod folders, metadata files or quoted globs. Point `--output` at
an installed mods directory to deploy directly. `--output` defaults to `out`.
Models and textures require `rdm4-bin` and `annotex` beside annomod; use the
[tools bundle](build-tools.md) or pass `--rdm4` and `--annotex` paths.

`--package` creates one ZIP per selected mod, including its bundled dependencies.
Templates support `{id}`, `{name}` and `{version}` from mod metadata. Packaging
requires `README.md` with a nonempty chapter matching `Version`, e.g. `## 1.2.3`.
Ordinary builds do not require release notes.

Local or URL dependencies in `Development.Bundle` (legacy `bundle`) are bundled.
Builds run `tests/**/*-input.xml` against matching `*-expectation.xml` fixtures.
Failures exit nonzero; a failed mod preserves its previous deployed output.
Builds cache conversions in `.modcache`; `--force` rebuilds.

`--anno-rda` supplies extracted game data (default: the mod's `.vanilla`).
`--refresh-assets` adds a game-cache refresh timestamp when deploying.
`--allow-empty` skips unmatched globs; `--list-inputs` lists metadata paths as JSON
without building. See `annomod build --help` for all options.

## Read Game Archives

The native game-data commands read RDA 2.0 and 2.2 archives, including compressed,
encrypted and memory-resident blocks. `--source` accepts a single `.rda`, a folder
of archives, a game installation containing `maindata/`, or extracted data with
`data/` at its root. No extraction is needed before indexing.

```sh
annomod list --source "/games/Anno 117" --filter "data/base/config/**"
annomod list --source config.rda --json
annomod read --source "/games/Anno 117" data/base/config/export/assets.xml
annomod extract --source config.rda --filter "**/*.xml" -o extracted
annomod index 117 --source "/games/Anno 117" -o generated --cache .annomod-cache
```

`list` reads archive directories without decompressing file contents. Paths use
forward slashes; `--json` adds uncompressed sizes and source archive paths.
A folder represents the effective tree: higher numbered archives override lower
ones per file. When `config.rda` or numbered `zz_patchfiles_*.rda` archives are
present, only these archives supply Anno 117's `data/base/config/` namespace.
Other folders merge all archives generically. `list`, `read`, `extract` and `index`
use the same selection policy. Single archives always expose their own files.

`--filter` is repeatable for `list` and `extract`; filters are combined with OR.
Globs match the complete path without case sensitivity: `*` matches within a
segment, `?` matches one character, and `**` spans directories. Without filters,
all files are included. Extraction preserves game-relative paths and overwrites
matching destination files. Empty matches return an error. Unsafe archive paths
and symlinks below the extraction destination are rejected.

`read` accepts exactly one game-relative filename and writes its original bytes
to stdout. Diagnostics go to stderr and errors return a nonzero exit status.

### GUID and Template Database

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

For builds, tests and packaging, see [build instructions](annomod-development.md).

## Convert FC and CF7

```sh
annomod fc --decode feedback.fc -o feedback.cf7
annomod fc --encode feedback.cf7 -o feedback.fc --overwrite
```

Aliases `-r`, `-w`, `-o` and `-y` match the FC/CF7 options used by
AnnoFCConverter. Without `-o`, the output uses the input basename with `.cf7`
or `.fc`. Existing outputs require `--overwrite`; input files (including aliases)
can never be overwritten. Failed conversions preserve existing outputs.

CF7 retains AnnoFCConverter's `CDATA[<byte count> <signed int32> ...]`
representation. Counts must match the payload and be divisible by four.
The codec preserves surrounding XML text, whitespace and IDs; it does not run
`$auto` ID repair. FC data is explicitly little-endian. Only FC/CF7 conversion
is provided, not AnnoFCConverter's other game formats.

Conversion uses the tooling-only `libs/annocodec` library. The in-game
`xmlops7` and `xmlops8` readers/writers remain unchanged, and patch/diff continue
to use those frozen implementations and their existing text representation.
`--capabilities` advertises `fcVersion: 1` and the `fc` command.

## Convert RDP particle effects

```sh
annomod rdp --decode sparks.rdp -o sparks.rdp.xml
annomod rdp --encode sparks.rdp.xml -o sparks.rdp
```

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
