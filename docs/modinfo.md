# Modinfo Specification

Place `modinfo.json` in the top-level folder of your mod. It is required for
Anno 117, Anno 2070 and Anno 1800 mod.io mods. Manually installed Anno 1800 mods
can load without it.

??? tip "Auto-completion and Template in Visual Studio Code"
    Use [Anno Modding Tools](https://anno-mods.github.io/vscode-anno/) to get template, auto-completion and tooltips for `modinfo.json` files.

    Ensure [anno.workspaceSchemas](vscode://settings/anno.workspaceSchemas) is enabled for auto-completion and tooltips.

    Press ++f1++ and run `Anno: Create Mod from Template` to generate a template.

## Mandatory Fields

{{all}}

For 1800 and 117, include these mandatory fields:
`ModID`, `Version`, `Category` and `ModName`, plus `Anno` and `Difficulty` for 117.

=== ":material-pillar: 117"
    ```json title="modinfo.json"
    {
        "Anno": 8,
        "Version": "1.0.0",
        "ModID": "first-mod-jakob",
        "Category": { "English": "Gameplay" },
        "ModName": { "English": "First Mod" },
        "Difficulty": "unchanged"
    }
    ```

    The game requires `Anno: 8`. Missing or invalid `Difficulty` produces a log error.

=== ":material-factory: 1800"
    ```json title="modinfo.json"
    {
        "Anno": 7,
        "Version": "1.0.0",
        "ModID": "first-mod-jakob",
        "Category": { "English": "Gameplay" },
        "ModName": { "English": "First Mod" }
    }
    ```

=== ":material-submarine: 2070"
    ```json title="modinfo.json"
    {
        "Anno": 5,
        "Version": "1.0.0",
        "ModID": "first-mod-jakob"
    }
    ```

    The runtime requires valid JSON without comments, integer `Anno: 5`, a non-empty
    `ModID` and a three-part numeric `Version`. Invalid packages are skipped and logged.
    Conditions and log labels use `ModID`, independent of the folder name.

    [Annomod CLI builds](./annomod.md#build-and-deploy-mods) also accept `Anno: 2070`
    in source metadata, name the package folder after `ModID`, and write runtime metadata with `Anno: 5`.

Field | Description
--- | ---
`Anno` | `8` for Anno 117; `5` for Anno 2070.<br/>`7` for Anno 1800 (optional but recommended for better tool support).
`Version` | Version with three numbers: `MAJOR.Minor.patch`.<br/><br/>`MAJOR`: increase when a new game is recommended. Use `0` if you don't guarantee not breaking save games.<br/>`Minor`: increase for feature additions.<br/>`patch`: bugfixes only.
`ModID` | Unique identifier of the mod.<br/>Use dashes and append the creator, e.g. `modname-creatorname`.<br/><br/>1800 only: the folder name is used if a mod has no `ModID` or `modinfo.json`.

## Game Setup

{{a117}}

```json title="modinfo.jsonc"
{
    // ..
    "Difficulty": "harder",
    "GameSetup": {
        "RequiresNewGame": false,
        "SafeToRemove": false,
        "Multiplayer": true,
        "Campaign": true
    }
}
```

|Name|Value|Effect|
|---|---|---|
|`Difficulty`[^difficulty]|`cheat`|e.g. no construction costs<br/><br/>Required metadata for Anno 117
|.|`easier`|makes the game easier, e.g. reduced needs consumption
|.|`unchanged`|is balanced similar as the vanilla game, e.g. new productions or quality of life features like free farmfield placement
|.|`harder`|makes the game harder
|`RequiresNewGame`|`true` or `false`|only works with a new savegame, for example like river slots.<br/>Default is `false`.
|`SafeToRemove`|`true` or `false`|can be removed from a savegame without leaving trails. For example construction menu reordering.<br/>Default is `false`.
|`Multiplayer`|`true` or `false`|can be used in multiplayer games.<br/>Default is `true`.
|`Campaign`|`true` or `false`|can be used in campaign games.<br/>Default is `true`.

[^difficulty]: The mod loader prints an error if the entry is missing or wrong.

## Dependencies

For Anno 2070, see [alphabetical loading and dependency limitations](./loading-order.md#anno-2070).

{{a1171800}}

Required dependencies do not set loading order. Add `LoadAfter` (117) or
`LoadAfterIds` (1800) when your patches need another mod to load first.
Use [ModID conditions](./modops/control.md#modid-condition) to apply optional compatibility patches.

=== ":material-pillar: 117"
    ```json title="modinfo.jsonc"
    {
        // ..
        "Dependencies": {
            "Require": [],
            "Optional": [],
            "LoadAfter": [],
            "Deprecate": [],
            "Incompatible": []
        }
    }
    ```

    |Name|Description
    |---|---
    |`Require`|List mods and DLCs that are required to use this mod.<br/>Missing dependencies result in log warning.
    |`Optional`|List mods and DLCs that enable further content in this mod.
    |`LoadAfter`|List mods to load before this mod.<br/>See also [loading order](./loading-order.md).
    |`Deprecate`|List mods that are replaced by this mod.<br/>A warning will be printed in the mod-loader.log. LoadAfter and Require will use the new ID.
    |`Incompatible`|List incompatible mods.<br/>Active incompatible mods result in log warning.

=== ":material-factory: 1800"
    ```json title="modinfo.jsonc"
    {
        // ..
        "ModDependencies": [],
        "LoadAfterIds": [],
        "DeprecateIds": [],
        "IncompatibleIds": []
    }
    ```

    |Name|Description
    |---|---
    |`ModDependencies`|List mods that are required to use this mod.<br/>Missing dependencies result in log warning.
    |`LoadAfterIds`|List mods to load before this mod.<br/>See also [loading order](./loading-order.md).
    |`DeprecateIds`|List mods that are replaced by this mod.
    |`IncompatibleIds`|List incompatible mods.<br/>Active incompatible mods result in log warning.

### Alternative Dependencies

{{a117}}

Use a `oneOf` group when any one of the listed mods or DLCs satisfies a requirement.
DLC identifiers such as `DLC 1` can also be used directly in `Require` and `Optional`.

```json title="modinfo.json (excerpt)"
{
    "Dependencies": {
        "Require": [
            { "oneOf": [ "mod-a", "mod-b" ] },
            "DLC 1"
        ]
    }
}
```

`annomod check` accepts `oneOf` groups; `annomod build` currently rejects them.

### DLC Dependencies

=== ":material-pillar: 117"

    Use DLC identifiers in `Dependencies.Require` or `Dependencies.Optional`.

    ```json title="modinfo.json (excerpt)"
    {
        "Dependencies": {
            "Require": [ "DLC 1" ]
        }
    }
    ```

    ??? info "DLC identifiers"

        | Identifier | DLC |
        | --- | --- |
        | `DLC 1` | Prophecies of Ash |
        | `DLC 2` | The Hippodrome |
        | `DLC 3` | Dawn of the Delta |

=== ":material-factory: 1800"

    `DLCDependencies` describes DLC requirements for mod metadata and managers.
    It does not set loading order.

    ```json title="modinfo.json (excerpt)"
    {
        "DLCDependencies": [
            { "DLC": "ThePassage", "Dependant": "partly" }
        ]
    }
    ```

    | `Dependant` | Meaning |
    | --- | --- |
    | `required` | The listed DLC is required. |
    | `partly` | The mod includes content for this DLC but can run without it. |
    | `atLeastOneRequired` | At least one DLC marked this way is required. |

    ??? info "DLC identifiers"

        | Identifier | DLC |
        | --- | --- |
        | `SunkenTreasures` | Sunken Treasures |
        | `Botanica` | Botanica |
        | `ThePassage` | The Passage |
        | `Anarchist` | The Anarchist |
        | `Christmas` | Holiday Pack |
        | `SeatOfPower` | Seat of Power |
        | `BrightHarvest` | Bright Harvest |
        | `LandOfLions` | Land of Lions |
        | `AmusementPark` | Amusements Pack |
        | `CityLife` | City Lights Pack |
        | `Docklands` | Docklands |
        | `Tourism` | Tourist Season |
        | `Highlife` | The High Life |
        | `VehicleSkins` | Vehicle Liveries Pack |
        | `PedestrianZone` | Pedestrian Zone Pack |
        | `VibrantCity` | Vibrant Cities Pack |
        | `SeedsOfChange` | Seeds of Change |
        | `EmpireOfTheSkies` | Empire of the Skies |
        | `NewWorldRising` | New World Rising |
        | `SeasonalDecorations` | Seasonal Decorations Pack |
        | `IndustryOrnaments` | Industrial Zone Pack |
        | `OldTown` | Old Town Pack |
        | `DragonGarden` | Dragon Garden Pack |
        | `Fiesta` | Fiesta Pack |

## Development Info

{{a1171800}}

Authoring settings for [Anno Modding Tools](https://anno-mods.github.io/vscode-anno/)
and [Annomod CLI builds](./annomod.md#build-and-deploy-mods). These are tool settings,
not game-loader dependencies.

=== ":material-animation-outline: Current"
    ```json title="modinfo.jsonc"
    {
        // ..
        "Development": {
            "Dependencies": [],
            "DeployPath": "${annoMods}/${modName}",
            "Bundle": []
        }
    }
    ```

    |Name|Description
    |---|---
    |`Dependencies`|Mods used by VS Code for patch analysis and GUID references.
    |`DeployPath`|Deployment path; default `${annoMods}/${modName}`.
    |`Bundle`|Mod folders or ZIP URLs to include as sub-mods when building.
=== ":material-close-octagon-outline: Deprecated"
    ```json title="modinfo.jsonc"
    {
        // ..
        "OptionalDependencies": [],
        "out": "${annoMods}/${modName}",
        "bundle": []
    }
    ```

    |Name|Description
    |---|---
    |`OptionalDependencies`|List of mods that should be loaded for patch error analysis and GUID references.
    |`out`|Target path for mod deployment.
    |`bundle`|List of mods that should be included as a sub mod.

`${modName}` expands to `[Category] ModName` using the English metadata.
`${annoMods}` is the configured mods folder in VS Code, or `--output` in the Annomod CLI.
Relative deployment paths are resolved from the source mod folder.

A required dependency expressed as a ZIP URL or relative folder is bundled during
builds and rewritten to its filename-based ModID. `Development.Bundle` bundles
content without adding a required dependency.

??? tip "Learn more about deploying mods."
    The Visual Studio Code [modding tools](https://anno-mods.github.io/vscode-anno/) can deploy your mods with automatic DDS generation, dependency downloads, etc.

    Check the [Deploy Mods](https://anno-mods.github.io/vscode-anno/tools/deploy/) documentation.

## Localized Info

{{a1171800}}

Use language-keyed objects for `Category`, `ModName`, and `Description`:

```json title="modinfo.jsonc"
{
    // ..
    "Category": {
        "English": "Buildings",
        "German": "Gebäude"
    },
    "ModName": {
        "English": "My Mod",
        "German": "Meine Mod"
    },
    "Description": {
        "English": "Adds a building."
    }
}
```

Include `English` in each localized object. Common language keys are `English`, `French`,
`German`, `Italian`, `Japanese`, `Korean`, `Polish`, `Russian`, and `Spanish`.

Language | Anno 117 | Anno 1800
--- | --- | ---
Simplified Chinese | `ChineseSimplified` | `Chinese`
Traditional Chinese | `ChineseTraditional` | `Taiwanese`
Brazilian Portuguese | `Brazilian` | —

`Category` and `ModName` are mandatory; `Description` is optional.
For Markdown descriptions, start inline text with `#` or reference a mod-relative
file with `"English": "file::README.md"`.

## GUID Reservations

{{a1171800}}

`CreatorName` identifies the creator's reservations in the
[GUID range registry](https://github.com/anno-mods/GuidRanges).
Annomod CLI checks accept that creator's registered ranges automatically.
Use `GuidRanges` for additional authorized reservations: a reservation name,
a single GUID, or an inclusive range mapped to its reservation name.

```json title="modinfo.json (excerpt)"
{
    "CreatorName": "Team Name",
    "GuidRanges": [
        "Your Name",
        { "1500000000": "Collaborator" },
        { "1500000100-1500000199": "Collaborator" }
    ]
}
```

Declarations do not register ranges or grant permission to use someone else's range.
See [publication checks](./annomod.md#check-mods) and [registration before publishing](./get-started.md).

## Additional Info

Optional metadata fields:

Field | Format
--- | ---
`CreatorName` | Creator name as a string. Annomod CLI checks require it when adding assets with `GUID` and `Template` or `BaseAssetGUID`; see [GUID reservations](#guid-reservations).
`CreatorContact` | Contact link as a string, e.g. a repository URL.
`KnownIssues` | Array of localized text objects, e.g. `[ { "English": "Known issue." } ]`. {{a1800}}
`DLCDependencies` | DLC requirements; see [DLC dependencies](#dlc-dependencies). {{a1800}}
`ModioResourceId` | Numeric mod.io resource ID. {{a1171800}}
`Custom` | Object for custom metadata; its contents are not validated. {{a117}}
`Options` | Value defaults and manager controls; see [Options](./options.md). {{a117}}
`Scripts` | Lua modules and lifecycle commands; see [Lua Scripts](./lua-scripts.md). {{a117}}

```json title="modinfo.jsonc"
{
    // ..
    "CreatorName": "Your Name",
    "CreatorContact": "https://github.com/your-name/your-mod"
}
```
