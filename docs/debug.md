# Troubleshooting

## Common Problems

| Problem | Check |
| --- | --- |
| Mod is missing or inactive | [Installation folders](./install.md#mod-folders), [activation](./profiles.md), required dependencies and duplicate installations. |
| Mod loads but has no effect | The mod's unlock requirements, [options](./options.md) and [new-game requirements](./modinfo.md#game-setup). |
| Crash or broken save | Test on a new game with only the affected mod and its required dependencies. Keep a backup of the original save; disabling a mod does not undo its effects on a save. |
| Mods work separately but fail together | Disable other mods in groups using [activation controls](./profiles.md), keeping required dependencies enabled, to identify the conflicting combination. |

## Log

The game writes a new `mod-loader.log` file every game start.
It lists loading order, patch and dependency issues.
Copy it after reproducing the problem, before restarting the game.

=== ":material-pillar: 117"
    ```plaintext
    <user documents>/Anno 117 - Pax Romana/mods/mod-loader.log
    ```
=== ":material-factory: 1800"
    ```plaintext
    <user documents>/Anno 1800/log/mod-loader.log
    ```

For Anno 2070, the log is in the [configured mods folder](./anno2070.md#install).

| Message | Action |
| --- | --- |
| Missing dependency | Install and enable the required mod. |
| Invalid metadata or XML | Reinstall the current mod release; report it if the error persists. |
| Unmatched patch target | Report it with the log and active mod list; a game update or another mod may have changed the target. |

## Report a Problem

Include the game and mod versions, steps to reproduce, active mods and their versions,
and the log from that run. Include a save if the problem only occurs there.
For fixing your own mod, see [Annomod CLI](./annomod.md#test-patches).
