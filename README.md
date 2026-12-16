# WD2_TonkaPatch

**TonkaPatch** is an ASI plugin for Watch_Dogs 2 (2016) that can:

- Skip the startup videos and epilepsy warning.
- Fix flickering lighting and shadows on modern GPUs.
- Apply 16x anisotropic filtering to material textures at every texture quality setting.
- Enable flip-model borderless presentation for VRR and uncapped framerates.

## Installation & Config

Place `WD2_TonkaPatch.asi` and `WD2_TonkaPatch.ini` beside `WatchDogs2.exe`.

Configure the INI before launching the game with Easy Anti-Cheat disabled.

## Building

Use Visual Studio 2026 with ClangCL, the Windows SDK, CMake 3.28 or newer, and Git.

```powershell
cmake --preset windows-x64-release
cmake --build --preset windows-x64-release
```

## Acknowledgements
- [PlayDay](https://github.com/playday3008) for [PatchFix](https://github.com/playday3008/PatchFix).
- [Deepo](https://github.com/Deepo) for [WD2SkyFix](https://github.com/Deepo/WD2SkyFix).
- [miru](https://discord.com/users/262441995153178625) for [Native Flickering Fix](https://discord.com/channels/345656208411328514/345660025290620929/1573466815953113160).
- [ThirteenAG](https://github.com/ThirteenAG) for [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) and [Hooking.Patterns](https://github.com/ThirteenAG/Hooking.Patterns).
- [cursey](https://github.com/cursey) for [safetyhook](https://github.com/cursey/safetyhook).
- [metayeti](https://github.com/metayeti) for [mINI](https://github.com/metayeti/mINI).
- [gabime](https://github.com/gabime) for [spdlog](https://github.com/gabime/spdlog).
