# Mod Activation

Close the game before editing activation files or renaming mod folders.

## Anno 117

[Taludas's Mod Manager](https://github.com/Taludas/Anno-117-Mod-Manager#presets-1)
can activate mods and save or switch profiles.

Profiles are stored in the user's Documents `Anno 117 - Pax Romana/mods/` folder:

| File | Purpose |
| --- | --- |
| `profile.txt` | Selects the profile loaded at startup. |
| `profiles/<name>.txt` | Lists enabled and disabled mods. |

```plaintext title="profile.txt"
ActiveProfile default
```

```plaintext title="profiles/default.txt"
EnableNewMods
# infinite-money-ubi
infinite-materials-ubi
```

Prefix a mod entry with `#` to disable it. `EnableNewMods` enables newly detected
mods by default; `# EnableNewMods` disables them by default.

Older game versions use `mods/active-profile.txt` with the same activation syntax.
The manager supports both formats.

## Anno 1800

Use the [in-game mod browser](https://www.anno-union.com/modding-in-anno-1800-faq/)
to deactivate mod.io mods while keeping them installed.

For manual activation control, `activation.json` in an installation or user Documents
`mods/` folder lists disabled ModIDs:

```json title="activation.json"
{
  "disabledIds": [ "mod-a", "mod-b" ]
}
```

The folder name is used when a mod has no `ModID` in `modinfo.json`.

## Disable a Manual Installation

Prefix a mod folder with `-` (117, 1800 and 2070):

```plaintext title="mods/"
├─ mod-a
├─ -mod-b
└─ mod-c
```

Anno 1800 also supports this for mod ZIP files. Folder renaming does not control
mod.io-managed installations; use the game's or manager's activation controls.
