# Test Patches with xmltest

{{all}}

Use xmltest to test patches against extracted game files without starting the game.
Download and extract `xmltest.zip` from the [releases page](https://github.com/jakobharder/anno-mod-loader/releases/latest).

Executable | Game
--- | ---
`xmltest117.exe` | Anno 117
`xmltest1800.exe` | Anno 1800

## Patch a File

Run the tool with the original game file and your mod's patch.
Use `-m` to specify the mod root so [includes](./modops/control.md#include) resolve correctly.

These examples assume the tools, an extracted `assets.xml`, and the `my-mod` folder are in the current directory.

=== ":material-pillar: 117"
    ```powershell
    .\xmltest117.exe -m my-mod -o patched.xml assets.xml my-mod\data\base\config\export\assets.xml
    ```
=== ":material-factory: 1800"
    ```powershell
    .\xmltest1800.exe -m my-mod -o patched.xml assets.xml my-mod\data\config\export\main\asset\assets.xml
    ```

The result is written to `patched.xml`. Add `-v` for detailed diagnostics,
or use `-s` instead of `-o` to check the patch without writing a file.

You can also test [CFG/FC patches](./cfg-fc-patches.md) and [InfoTip patches](./infotips.md).
Use the original game file as the target and its `.xml` sidecar as the patch.
Choose an `.xml` output filename to inspect binary files as XML.

## Show an Asset

Print an asset by GUID:

```powershell
.\xmltest117.exe -c show assets.xml 1010372
```

## Compare Changes

```powershell
.\xmltest117.exe -c diff -m my-mod assets.xml my-mod\data\base\config\export\assets.xml
```

This prints patched and original XML for changed assets.
For a visual comparison, use [Anno Modding Tools](https://anno-mods.github.io/vscode-anno/editing/analysis/).

## Options

The examples use `xmltest117.exe`; use `xmltest1800.exe` and the corresponding
[file paths](./file-structure.md) for Anno 1800.
Pass option values as separate arguments, e.g. `-c diff`.

Option | Description
--- | ---
`-c command` | `patch` (default), `show`, or `diff`.
`-m path` | Mod root. Defaults to the current directory. Repeat for additional include search roots.
`-p path` | Apply another mod's patch first. Repeat in loading order; dependencies are not discovered automatically.
`-o path` | Output file. Defaults to `patched` plus the input extension. Used by `patch` only.
`-s` | Skip writing the patched file. Cannot be combined with `-o`.
`-v` | Verbose diagnostics.
`-i relative-path` | Read patch content from standard input for this mod-relative file. Target and patch arguments are still required.

Run either tool without arguments to print usage.
Check diagnostics and the result alongside the game's [mod-loader.log](./debug.md).

Note: The 117 tool uses [modinfo defaults](./options.md#options-file) and treats the main mod and explicit `-p` mods as active. It does not read the game's user options or activation list.

## Read Game Archives

The native game-data commands read RDA 2.0 and 2.2 archives, including compressed,
encrypted and memory-resident blocks. `--source` accepts a single `.rda`, a folder
of archives, a game installation containing `maindata/`, or extracted data with
`data/` at its root. No extraction is needed before indexing.

```sh
xmltest117 -c list --source "/games/Anno 117" --filter "data/base/config/**"
xmltest117 -c list --source config.rda --json
xmltest117 -c read --source "/games/Anno 117" data/base/config/export/assets.xml
xmltest117 -c extract --source config.rda --filter "**/*.xml" -o extracted
xmltest117 -c index --source "/games/Anno 117" -o generated --cache .xmltest-cache
```

Use `xmltest1800` and its game-relative paths for Anno 1800. Existing patch,
show and diff invocations are unchanged. `--capabilities` returns machine-readable
feature versions so integrations can retain compatibility with older binaries.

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
  property names. xmltest resolves vanilla template inheritance once, including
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

For builds, tests and packaging, see [xmltest development](xmltest-development.md).
