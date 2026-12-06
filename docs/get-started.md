# Get Started

1. **Create a mod.** In [Anno Modding Tools for VS Code](https://anno-mods.github.io/vscode-anno/get-started/),
   run `Anno: Create Mod from Template`. Alternatively, copy a
   [template](./templates.md)
   and edit [modinfo.json](./modinfo.md).
2. **Choose GUIDs for new assets.** For personal mods and first experiments, use the
   personal range `2001000000–2001009999`. Before publishing, reserve your own range in the
   [GUID range registry](https://github.com/anno-mods/GuidRanges) for your game,
   replace personal GUIDs with your reserved GUIDs, and set `CreatorName` in `modinfo.json`
   to your registered name. References and patches to existing assets keep their original GUIDs.
   **Mods on mod.io are moderated against registered GUID ranges.**
3. **Write a patch.** Follow [Get Started with ModOps](./modops/index.md).
4. **Check and try it.** Download the [annomod CLI](https://github.com/jakobharder/anno-mod-loader/releases), add its directory
   to `PATH`, and run:

    ```powershell
    annomod check "C:\anno\my-mod" --rda "C:\Games\Anno 117"
    annomod build "C:\anno\my-mod" --output "C:\Games\Anno 117\mods"
    ```

    Personal-use GUIDs trigger publication errors in these checks; use `annomod build --no-checks`
    for local experiments. Start the game, enable your mod, and check the [log](./debug.md#log) if it fails.
