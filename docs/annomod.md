# Annomod CLI

Check mods, test patches and build packages for Anno 1800, 117 and 2070.

!!! info "Download"
    Download the latest version at [GitHub Releases](https://github.com/jakobharder/anno-mod-loader/releases).

    Use [GitHub Actions](./github-actions.md) for automated builds and mod.io uploads.

Use `annomod <command> --help` for all options.

## Check Mods

```powershell
annomod check "C:\anno\my-mod" --rda "C:\Games\Anno 117" --mods "C:\anno\mods"
```

Pass a mod folder or `modinfo.json`/`modinfo.jsonc` file.
Nested mods are included by default and checked separately.

### Options

| Option | Description |
| --- | --- |
| `--rda path` | Game installation, RDA archive or extracted data for patch execution. |
| `--mods folder` | Find [required mods](./modinfo.md#dependencies). Repeat for additional folders. These mods are not checked themselves. |
| `--nested none\|author\|all` | Include no nested mods, only those matching the root mod's CreatorName, or all (default). Missing creator names do not match. |
| `--no-guidranges` | Use built-in [GUID ranges](https://github.com/anno-mods/GuidRanges) without downloading updates. Unknown reservations are not rejected. |
| `--game 1800\|117\|2070` | Require matching game metadata. Otherwise, use the game declared by the mod. |
| `--json` | Write machine-readable findings and coverage to standard output. |
| `--warnings-as-errors` | Fail for warnings as well as errors. |

Rules and a GUID range snapshot are built in. By default, GUID checks download the current registry using `curl`.
Registry download failures exit with status 2; use `--no-guidranges` for the bundled snapshot.
With `--no-guidranges`, personal-use GUIDs, declaration syntax and known reservations are still checked; GUID checks apply to every asset definition and need no game data.
Each issue is printed on one line with its file, line number and reason. Line `0` means the engine supplied no source line.
Errors fail the command; warnings do not, unless `--warnings-as-errors` is set.

!!! note "Incomplete Checks"
    Metadata, GUID, XML and include checks run without game data.
    XPath and patch execution checks need `--rda` and all required dependency mods, found via `--mods`.
    Missing game data or dependencies skip patch execution and mark checks incomplete.

??? info "JSON Output"
    `--json` writes results to standard output. `message` contains the specific reason;
    `details` retains additional evidence. `summary.complete: false` means checks were skipped.

### Rules

| Rule | Result |
| --- | --- |
| Missing or invalid `modinfo.json(c)` | Error |
| Literal asset GUID outside the safe range without a registered reservation | Error |
| Personal-use asset GUID definition (`2001000000–2001009999`) | Error |
| Missing CreatorName when adding assets | Error |
| Invalid GuidRanges declaration | Error |
| Unregistered asset GUID | Error |
| Asset GUID outside CreatorName and declared GuidRanges reservations | Error |
| Unknown properties in `modinfo.json(c)` | Warning |
| Invalid DLC declaration | Warning |
| Non-UTF-8 modinfo.json(c) | Warning |
| Resource path contains uppercase letters or spaces | Warning |
| Malformed XML | Warning |
| Invalid ModOp or XPath | Warning |
| Broken include | Warning |
| Unmatched operation target | Warning |
| Engine mutation target limit exceeded | Warning |

## Test Patches

Use `diff` to inspect a patch without starting the game:

```powershell
annomod diff 117 "data/base/config/export/assets.xml" `
  "C:\anno\my-mod\data\base\config\export\assets.xml" `
  --rda "C:\Games\Anno 117" --mod "C:\anno\my-mod"
```

The game argument selects the patch engine: `1800`, `117` or `2070`.
Targets may be local files or game-relative paths with `--rda`.

For unmatched targets, check [helper context](./modops/xpath.md#helper-context),
[conditions](./modops/control.md#condition) and prerequisite mods supplied with `--prepatch`
in [loading order](./loading-order.md).
[VS Code](https://anno-mods.github.io/vscode-anno/editing/analysis/) also provides analysis and diffs.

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

Extraction overwrites matching output files and removes files marked deleted in the game's
file database, when available. `--filter` limits both extraction and deletion to matching paths.
Other existing files are preserved.
Use a new, empty output folder for a clean extraction.

## Build and Deploy Mods

```powershell
annomod build "C:\anno\my-mod" --output "C:\anno\mods"
annomod build "C:\anno\my-mod" --output "C:\anno\mods" --package "{name}-{version}.zip"
```

Builds check modinfo, CreatorName, personal-use GUIDs and GuidRanges declarations
before deployment or packaging. No game data is needed; declared reservations use the current GitHub registry.
Cached builds are checked again.

| Option | Description |
| --- | --- |
| `--no-guidranges` | Use built-in GUID ranges without downloading updates. Unknown reservations are not rejected. |
| `--no-checks` | Skip these quality checks. Validation required to perform the build still applies. |

Inputs may be mod folders, metadata files or quoted globs.
Globs select outermost mods; nested mods stay inside their parent's package.
Name a nested mod explicitly to build it separately.
See [conversions](#conversions) for file selection and conversion rules.

Packaging includes nested mods and bundled dependencies. Only each selected package
root requires a nonempty `README.md` chapter matching its `Version`, e.g. `## 1.2.3`.
Package names support `{id}`, `{name}` and `{version}`.
A failed build preserves the previous deployed output.

### Limitations

{{a117}} `annomod check` accepts `oneOf` dependency groups; `annomod build` currently rejects them.

### Conversions

By default, builds preserve the mod tree and apply conversions where needed.
Converted files replace existing outputs at the same path; conversion sources are
omitted. Hidden files and folders, `out/` and root build fixtures in `tests/` are excluded.
Nested mods are copied unchanged at their existing paths. Their converters are
not run; include finished files. Their metadata is checked along with the parent
before publication.

=== ":material-animation-outline: 117 & 1800"

    Without a `converter` setting, builds apply these conversions and copy other files unchanged:

    | Files | Action |
    | --- | --- |
    | `.cf7` | Convert to `.fc`. |
    | `.rdp.xml` | Convert to `.rdp`. |
    | `.gltf`, excluding `propsonly*` | Convert models to `rdm/` and animations to `anim/`, with up to 5 model LODs. |
    | `.cfg.yaml` | Generate `.cfg` and accompanying `.ifo` / `.fc` files when available. |
    | `*_{diff,norm,height,metal,mask,rga,r_a,r_a+b}.png` | Convert to DDS in `maps/`, with 3 LODs. |
    | `icon*.png` | Copy PNG and generate DDS LODs beside it. |

    Model, texture, `.cf7`, `.rdp.xml` and `.cfg.yaml` conversion rules apply under
    `data/`, `products/` and `shared/`. Metadata is written to `modinfo.json`.

=== ":material-submarine: 2070"

    Without a `converter` setting, builds copy the mod tree without format conversions.
    Nested mods remain unsupported for Anno 2070.

#### Custom Rules

The top-level `converter` array in `modinfo.json` replaces default copying and
conversion rules. Rules select files relative to the mod root; unmatched files
are omitted. Nested mod folders are still copied unchanged.
Entries run in order; patterns support `*`, `**`, `{a,b}` and `!(pattern)`.

```json title="modinfo.json (excerpt)"
{
  "converter": [
    { "action": "static", "pattern": "data/**/*.xml" },
    { "action": "texture", "pattern": "data/**/*_diff.png", "lods": 2, "changePath": "maps" },
    { "action": "modinfo" }
  ]
}
```

| Action | Result |
| --- | --- |
| `static` | Copy matching files. |
| `cf7` | Convert `.cf7` to `.fc`. |
| `rdpxml` | Convert `.rdp.xml` to `.rdp`. |
| `gltf` | Convert glTF models and animations to `.rdm`. |
| `cfgyaml` | Generate CFG variants from `.cfg.yaml`. |
| `texture` | Convert PNG textures to DDS. |
| `modinfo` | Write deployment metadata. |

`lods` sets the model or texture LOD count. `changePath` selects an output subfolder
relative to each source file's folder.
Include `modinfo` to generate metadata for 117 and 1800; 2070 metadata is generated automatically.
