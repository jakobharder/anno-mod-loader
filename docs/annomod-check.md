# Check Mods with annomod

Check [modinfo](./modinfo.md), GUIDs and XML patches.

## Check a Mod

```powershell
annomod check C:\Mods\my-mod --rda "C:\Games\Anno 117" --mods C:\Mods
```

Pass a mod folder or `modinfo.json`/`modinfo.jsonc` file.
Nested mods are included by default and checked separately.

## Options

| Option | Description |
| --- | --- |
| `--rda path` | Game installation, RDA archive or extracted data for patch and GUID checks. |
| `--mods folder` | Find [required mods](./modinfo.md#dependencies). Repeat for additional folders. These mods are not checked themselves. |
| `--nested none\|author\|all` | Include no nested mods, only those matching the root mod's CreatorName, or all (default). Missing creator names do not match. |
| `--no-guidranges` | Skip downloading and checking [GUID ranges](https://github.com/anno-mods/GuidRanges). |
| `--game 1800\|117\|2070` | Require matching game metadata. Otherwise, use the game declared by the mod. |
| `--json` | Output machine-readable findings and coverage. |
| `--warnings-as-errors` | Fail for warnings as well as errors. |

GUID checks download the current registry using `curl`.
Errors fail the command; warnings do not, unless `--warnings-as-errors` is set.

!!! note "Incomplete Checks"
    Missing game data or required mods can leave checks incomplete.

??? info "JSON Output"
    `--json` writes results to standard output. `message` contains the rule name;
    `details` contains the explanation. `summary.complete: false` means checks were skipped.

    Registry download failures exit with status 2; no bundled registry fallback is used.

## Rules

| Rule | Result |
| --- | --- |
| Missing or invalid `modinfo.json(c)` | Error |
| Literal asset GUID outside the safe range without a registered reservation | Error |
| Personal-use asset GUID definition (`2001000000–2001009999`) | Error |
| Missing CreatorName when adding non-vanilla assets | Error |
| Invalid GuidRanges declaration | Error |
| Unregistered new asset GUID | Error |
| New asset GUID outside CreatorName and declared GuidRanges reservations | Error |
| Resource path contains uppercase letters or spaces | Warning |
| Malformed XML | Warning |
| Invalid ModOp or XPath | Warning |
| Broken include | Warning |
| Unmatched operation target | Warning |
| Engine mutation target limit exceeded | Warning |
