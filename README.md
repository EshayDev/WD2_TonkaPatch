# WD2_TonkaPatch

**TonkaPatch** is an ASI plugin for Watch_Dogs 2 (2016) that can:

- Skip the startup videos and epilepsy warning.
- Keep the game running when it loses focus.
- Limit CPU affinity to prevent crashes on processors with 16 or more threads.
- Reduce driving stutter by spreading large texture loads across frames.
- Fix sideways sliding when strafing above 60 FPS.
- Prevent sudden stops when hacking while running forward with a controller.
- Adjust the controller dead zone and response curve for on-foot movement.
- Adjust the right stick dead zone for camera movement and aiming.
- Adjust the controller steering dead zone and optionally use a linear response.
- Restore impulse trigger rumble on Xbox controllers.
- Allow the FOV slider to affect all driving cameras.
- Disable camera auto-centering separately on foot and while driving.
- Remove pillarboxing from in-engine cutscenes on ultrawide displays.
- Fix flickering lighting and shadows on modern GPUs.
- Apply 16x anisotropic filtering to material textures at every texture quality setting.
- Enable flip-model borderless presentation for VRR and uncapped framerates.
- Upscale or apply native resolution anti-aliasing with NVIDIA DLSS, AMD FSR or Intel XeSS.
- Generate additional frames with NVIDIA DLSS, AMD FSR or Intel XeSS Frame Generation.
- Reduce input latency during frame generation with NVIDIA Reflex, AMD Anti-Lag 2 or Intel XeLL.
- Unlock all ULC and DLC for offline profiles.
- Reveal selected collectible categories on the map.

## Installation & Config

Place `WD2_TonkaPatch.asi`, `WD2_TonkaPatch.ini` and the included DLLs beside the game's executable.

Configure settings in `WD2_TonkaPatch.ini`.

## Building

Use Visual Studio 2026 with ClangCL, the Windows SDK, CMake 4.2 or newer, and Git.

```powershell
cmake --preset windows-x64-release
cmake --build --preset windows-x64-release
cmake --install build/x64 --config Release --prefix build/install
```

## Acknowledgements

- [PlayDay](https://github.com/playday3008) for [PatchFix](https://github.com/playday3008/PatchFix).
- [Deepo](https://github.com/Deepo) for [WD2SkyFix](https://github.com/Deepo/WD2SkyFix).
- [RoseTheFlower](https://github.com/RoseTheFlower) for [WD2UltrawideRose](https://github.com/RoseTheFlower/UltrawideIndex).
- [xStealthLiquid](https://github.com/xStealthLiquid) for [High FPS Movement Fix](https://github.com/xStealthLiquid/watchdogs2-highfps-movement-fix).
- [Lolle2000la](https://github.com/Lolle2000la) for [High FPS Physics & Movement Fix](https://github.com/Lolle2000la/watchdogs2-highfps-movement-fix).
- [みる97](https://github.com/mlleemiles) for [Native Flickering Fix](https://discord.com/channels/345656208411328514/345660025290620929/1573466815953113160).
- [0xOFF](https://www.nexusmods.com/profile/0xOFF) for [Collectibles Reveal](https://www.nexusmods.com/watchdogs2/mods/393).
- [NVIDIA](https://github.com/NVIDIA) for the [DLSS SDK](https://github.com/NVIDIA/DLSS) and [Streamline](https://github.com/NVIDIA-RTX/Streamline).
- [AMD](https://github.com/GPUOpen-LibrariesAndSDKs) for the [FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) and [Anti-Lag 2 SDK](https://github.com/GPUOpen-LibrariesAndSDKs/AntiLag2-SDK).
- [Intel](https://github.com/intel) for the [XeSS SDK](https://github.com/intel/xess).
- [ThirteenAG](https://github.com/ThirteenAG) for [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) and [Hooking.Patterns](https://github.com/ThirteenAG/Hooking.Patterns).
- [cursey](https://github.com/cursey) for [safetyhook](https://github.com/cursey/safetyhook).
- [metayeti](https://github.com/metayeti) for [mINI](https://github.com/metayeti/mINI).
- [gabime](https://github.com/gabime) for [spdlog](https://github.com/gabime/spdlog).
