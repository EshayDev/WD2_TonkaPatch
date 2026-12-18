# WD2_TonkaTools

Load Watch_Dogs 2 data packs in a configurable order without replacing the game's archives.

## Installation

Place `WD2_TonkaTools.asi` and `WD2_TonkaTools.ini` beside `WatchDogs2.exe` in `bin` for Steam and Ubisoft Connect, or `bin_plus` for Ubisoft+. Use Ultimate ASI Loader and play offline with Easy Anti-Cheat disabled. TonkaPatch is optional.

Put each pack in its own folder under `data_win64\TonkaTools`. Use game-relative loose paths or a matching FAT/DAT pair named after the folder or `patch3`. A pair takes precedence over loose files in the same folder. Flat pairs are also supported. Use uncompressed WD2 FAT5 v11 packs or compatible stock-format archives. Native DLLs, ASIs and ScriptHook mods are not data packs.

Only install native packs from sources you trust. Keep the DLL named by `Provider` beside the pack’s `pack.ini`. TonkaTools skips the entire generated pack if a higher-priority pack already supplies one of its files.

Launch once to discover packs. Move entire sections higher in the INI to give them priority. The first enabled pack wins each conflicting file. Check `WD2_TonkaTools.log` for conflicts. Restart after changes. Keep external patch3 archives separate from the game root if you want TonkaTools to control their order.

An optional `pack.ini` can supply a display name, description, initial state and comma-separated folder IDs for initial placement:

```ini
[Pack]
Name=Example
Description=Replace the example texture.
Enabled=true
Before=City Textures
```

## Optional features

Packs can expose switches in their own section of `WD2_TonkaTools.ini`. Restart the game after changing them.

For example, a folder pack with the following `pack.ini` loads `variants/menu-10.fat` and its matching DAT by default. Each digit follows the listed setting order. Supply a pair for each nonzero combination. All switches off leaves the original assets alone. Variant groups replace the normal pack archive and must not share assets.

```ini
[Variants]
menu=HideNews,HideTutorials

[Settings]
HideNews=true
HideTutorials=false
```

## Building

From the TonkaTools directory:

```powershell
cmake -S . -B ../build/tt -A x64 -T ClangCL
cmake --build ../build/tt --config Release
ctest --test-dir ../build/tt -C Release
```

## Acknowledgements

- [Gibbed](https://github.com/gibbed) for [Disrupt Tools](https://github.com/gibbed/Gibbed.Disrupt).
- [ThirteenAG](https://github.com/ThirteenAG) for [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader).
- [cursey](https://github.com/cursey) for [safetyhook](https://github.com/cursey/safetyhook).
- [metayeti](https://github.com/metayeti) for [mINI](https://github.com/metayeti/mINI).
- [gabime](https://github.com/gabime) for [spdlog](https://github.com/gabime/spdlog).
