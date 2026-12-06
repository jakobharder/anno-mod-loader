# Get Started

1. Create a mod.<br/>
   In [Anno Modding Tools for VS Code](https://anno-mods.github.io/vscode-anno/get-started/),
   run `Anno: Create Mod from Template`. Alternatively, copy a
   [template](./templates.md)
   and edit [modinfo.json](./modinfo.md).
2. Choose GUIDs for new assets.<br/>
   For personal mods and first experiments, use the
   personal range `2001000000–2001009999`. Before publishing, reserve your own range in the
   [GUID range registry](https://github.com/anno-mods/GuidRanges) for your game,
   replace personal GUIDs with your reserved GUIDs, and set `CreatorName` in `modinfo.json`
   to your registered name. References and patches to existing assets keep their original GUIDs.
   Mods on mod.io are moderated against registered GUID ranges.
3. Write a patch.<br/>
   Follow [Get Started with ModOps](./modops/index.md).
4. Check and try it.<br/>
   Use [Anno Modding Tools for VS Code](https://anno-mods.github.io/vscode-anno/editing/analysis/)
   to check patches and [deploy your mod](https://anno-mods.github.io/vscode-anno/tools/deploy/),
   or use the [Annomod CLI](./annomod.md).

    Personal-use GUIDs fail CLI checks; use `annomod build --no-checks` for local experiments.
    Anno 117 example with registered GUIDs:

    ```powershell
    annomod check "C:\anno\my-mod" --rda "C:\Games\Anno 117"
    annomod build "C:\anno\my-mod" --output "C:\Games\Anno 117\mods"
    ```

    Start the game, enable your mod, and check the [log](./debug.md#log) if it fails.

## Tools

- [Community modding guide](https://github.com/anno-mods/modding-guide): tutorials and
  guides for creating mods.
- Blender plugins for [Anno 117](https://github.com/anno-mods/Blender-Anno-117)
  and [Anno 1800](https://github.com/anno-mods/Blender-Anno-1800): import, edit and export
  graphics assets. Follow each plugin's installation and dependency instructions.
- [Anno Modding Tools for VS Code](https://anno-mods.github.io/vscode-anno/get-started/):
  create a mod from a template, browse assets and edit patches.
- [RDAExplorer](https://github.com/anno-mods/RDAExplorer): browse and extract game archives
  using a graphical interface on Windows.
- [Annomod CLI](./annomod.md): extract game data, inspect assets with `show`, test patches
  with `diff`, validate with `check`, and build mods. Use `annomod <command> --help` for options.
- [FileDBReader](https://github.com/anno-mods/FileDBReader): convert supported binary
  game files to and from XML for editing.
- [XML patch reference](./modops/index.md): look up supported patch operations and syntax.

## AI Agents

When using an AI assistant or a coding agent, share this page along with the change you want.
Ask the assistant to follow these requirements:

- Confirm the target game: Anno 117, 1800 or 2070. Use its templates and patch syntax.
- Inspect game data or working examples before choosing asset GUIDs, XML fields or XPath targets.
  Ask for missing game data instead of inventing definitions.
- Follow the linked documentation, [mod structure](./file-structure.md) and GUID requirements above.
  Keep changes limited to the requested behavior.
- Prefer the tools above over custom extraction, conversion or patch-validation scripts.
- Run `annomod check` with game data and required dependency mods. Fix reported errors,
  address warnings, and report any unresolved findings or skipped checks.
