# Annomod CLI

Check mods, test patches and build packages for Anno 1800, 117 and 2070.
Download the [tools bundle](./build-tools.md) and use `annomod <command> --help` for all options.

## Check Mods

```powershell
annomod check C:\Mods\my-mod --rda "C:\Games\Anno 117" --mods C:\Mods
```

Pass a mod folder or `modinfo.json`/`modinfo.jsonc` file.
Nested mods are included by default and checked separately.

### Options

| Option | Description |
| --- | --- |
| `--rda path` | Game installation, RDA archive or extracted data for patch and GUID checks. |
| `--mods folder` | Find [required mods](./modinfo.md#dependencies). Repeat for additional folders. These mods are not checked themselves. |
| `--nested none\|author\|all` | Include no nested mods, only those matching the root mod's CreatorName, or all (default). Missing creator names do not match. |
| `--no-guidranges` | Use built-in [GUID ranges](https://github.com/anno-mods/GuidRanges) without downloading updates. Unknown reservations are not rejected. |
| `--game 1800\|117\|2070` | Require matching game metadata. Otherwise, use the game declared by the mod. |
| `--json` | Write machine-readable findings and coverage to standard output. |
| `--warnings-as-errors` | Fail for warnings as well as errors. |

Rules and a GUID range snapshot are built in. By default, GUID checks download the current registry using `curl`.
With `--no-guidranges`, personal-use GUIDs, declaration syntax and known reservations are still checked; ownership checks need game data.
Errors fail the command; warnings do not, unless `--warnings-as-errors` is set.

!!! note "Incomplete Checks"
    Missing game data or required mods can leave checks incomplete.

??? info "JSON Output"
    `--json` writes results to standard output. `message` contains the rule name;
    `details` contains the explanation. `summary.complete: false` means checks were skipped.

    Registry download failures exit with status 2; no automatic snapshot fallback is used.

### Rules

| Rule | Result |
| --- | --- |
| Missing or invalid `modinfo.json(c)` | Error |
| Literal asset GUID outside the safe range without a registered reservation | Error |
| Personal-use asset GUID definition (`2001000000–2001009999`) | Error |
| Missing CreatorName when adding assets | Error |
| Invalid GuidRanges declaration | Error |
| Unregistered new asset GUID | Error |
| New asset GUID outside CreatorName and declared GuidRanges reservations | Error |
| Unknown properties in `modinfo.json(c)` | Warning |
| Invalid DLC declaration | Warning |
| Non-UTF-8 modinfo.json(c) | Warning |
| Resource path contains uppercase letters or spaces | Warning |
| Malformed XML | Warning |
| Invalid ModOp or XPath | Warning |
| Broken include | Warning |
| Unmatched operation target | Warning |
| Engine mutation target limit exceeded | Warning |

`shared-pools-and-definitions` is exempt from the CreatorName requirement.

## Test Patches

Use `diff` to inspect a patch without starting the game:

```powershell
annomod diff 117 data/base/config/export/assets.xml `
  C:\Mods\my-mod\data\base\config\export\assets.xml `
  --rda "C:\Games\Anno 117" --mod C:\Mods\my-mod
```

The game argument selects the patch engine: `1800`, `117` or `2070`.
Targets may be local files or game-relative paths with `--rda`.
`--source` remains available as an alias for `--rda`.

| Command | Result |
| --- | --- |
| `diff <game> <target> <patch>` | Show changed assets before and after patching; other XML targets show the full document. |
| `patch <game> <target> <patch>` | Write the patched target to a file. |
| `show <game> <target> <GUID>` | Show an asset from the target. |

### Options

| Option | Description |
| --- | --- |
| `--rda path` | Read the target from an installation, RDA archive or extracted data. |
| `--mod folder` | Mod root for includes and metadata. Default: working directory. |
| `--prepatch folder` | Apply prerequisite mods first, in the supplied order. Repeat for additional mods. |
| `--output file` | Output file. `patch` defaults to `patched` plus the target extension; `diff` and `show` use standard output. |
| `--no-output` | Apply without writing a result (`patch` only). |
| `--verbose` | Include detailed diagnostics and timings. |

Anno 117 uses defaults from `modinfo.json`; user options and activation lists are not read.
For Anno 2070, see [package requirements](./anno2070.md#create-mods).

!!! note "Patch Results"
    Patch diagnostics do not fail the command. Use `check` for validation exit statuses.
    Outputs cannot overwrite inputs.

## Extract All Game Files

Pass the game installation as the source to extract all files from its RDA archives:

```powershell
annomod extract "C:\Games\Anno 117" -o "C:\anno\rda-117"
```

For Anno 1800 or 2070, use that game's installation path instead.
The source can also be a single RDA archive, a folder of archives, or extracted game data.
No `--filter` is needed to extract everything.

Archives are merged by filename in natural numeric order. For Anno 117, this places
regular archives before `zz_patchfiles_*.rda`, with patch numbers in ascending order.
All discovered patches contribute files; each path is extracted once using its latest version.
For `data/base/config/`, Anno 117 uses only `config.rda` and numbered `zz_patchfiles_*.rda` archives.

Matching destination files are overwritten, but unrelated existing files are not removed.
Use a new, empty output folder for a clean extraction.

## List, Read and Index Game Data

These commands also take a positional source path. `index` takes the game version first:

```powershell
annomod list "C:\Games\Anno 117" --filter "**/*.xml"
annomod read "C:\Games\Anno 117" data/base/config/export/assets.xml
annomod index 117 "C:\Games\Anno 117" -o "C:\anno\index-117"
```

`list --json` includes file sizes and source archives. `read` writes the original file bytes
to standard output. `index` writes `database.json`; use `-o -` to write JSON to standard output.
`index` supports Anno 1800 and 117.
For these commands and `extract`, `--source path` and `--rda path` remain available
as alternatives to the positional source.

## Build and Deploy Mods

```powershell
annomod build C:\Workspace\my-mod --output C:\Mods
annomod build C:\Workspace\my-mod --output C:\Mods --package "{name}-{version}.zip"
```

Builds check modinfo, CreatorName, personal-use GUIDs and GuidRanges declarations
before deployment or packaging. No game data is needed; declared reservations use the current GitHub registry.
Cached builds are checked again.

| Option | Description |
| --- | --- |
| `--no-guidranges` | Use built-in GUID ranges without downloading updates. Unknown reservations are not rejected. |
| `--no-checks` | Skip these quality checks. Validation required to perform the build still applies. |

Inputs may be mod folders, metadata files or quoted globs.
Model and texture conversions need the converters from the [tools bundle](./build-tools.md).
Builds run `tests/**/*-input.xml` against matching `*-expectation.xml` fixtures.

Packaging includes bundled dependencies and requires a nonempty `README.md` chapter
matching the mod's `Version`, e.g. `## 1.2.3`.
Package names support `{id}`, `{name}` and `{version}`.
A failed build preserves the previous deployed output.
