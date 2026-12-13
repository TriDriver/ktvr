# KTVR – VR mod for WRC 9 (OpenXR)

KTVR brings **WRC 9** to virtual reality. When you drive from the cockpit, the camera follows your head (rotation and position) with true stereo rendering through OpenXR. Menus, intros, pause, replays and outside cameras automatically appear on a large virtual screen in front of you.

Works with SteamVR, Meta/Oculus, WMR, Pimax and Virtual Desktop. On Linux via Proton it also works with Monado and WiVRn.

**[⬇ Download the latest release](https://github.com/TriDriver/ktvr/releases/latest)**

> **Status: version 0.3.2.** Tested with the Steam version of WRC 9 on Linux with Proton. Windows reports are very welcome. Please open an issue and attach your `ktvr.log`.
>
> Unofficial fan mod. Not affiliated with Nacon, KT Racing/Kylotonn or the WRC Promoter. Use at your own risk.

---

## Features

- Head tracking (rotation and position) in cockpit and driver cameras
- Automatic switching between VR and the virtual screen
- Recenter with F8, automatically when you first start driving, and (depending on the runtime) with the headset button
- Correct stage times and replays (see `SyncedAFRRightFactor` below)
- WRC 9 Steam and Epic versions

## Installation

1. Download the zip from the [releases page](https://github.com/TriDriver/ktvr/releases/latest).
2. Copy `dinput8.dll` and `ktvr.ini` into the folder that contains `WRC9.exe`.
3. Select **DirectX 11** in the game or launcher. DX12 is not supported.
4. In game: **V-Sync off**, **frame limiter off**, anti-aliasing **FXAA or off** (no TAA), motion blur off. The headset sets the pace.
5. Choose the **cockpit or driver camera**.
6. Start your OpenXR runtime (e.g. SteamVR or the Meta app), then the game.

Uninstall: delete `dinput8.dll` and `ktvr.ini`.

### Linux / Proton

- Steam launch options: `WINEDLLOVERRIDES="dinput8=n,b" %command%`. Without it, Wine loads its own dinput8 and the mod does not start.
- **SteamVR for Linux** needs nothing else. For **Monado/WiVRn** also expose the runtime and its socket, for example:
  `XR_RUNTIME_JSON=/usr/share/openxr/1/openxr_monado.json PRESSURE_VESSEL_FILESYSTEMS_RW=$XDG_RUNTIME_DIR/monado_comp_ipc WINEDLLOVERRIDES="dinput8=n,b" %command%`
  (Adjust the paths. For WiVRn use `openxr_wivrn.json` and `$XDG_RUNTIME_DIR/wivrn/comp_ipc`.)
- `ktvr.log` is written to the game folder (Steam library, not the Proton prefix).

## Modes and keys

| Mode | Behavior |
|---|---|
| **Automatic** (default) | VR camera while you drive from the cockpit or driver camera. Menus, intros, loading screens, pause, replays and outside cameras appear on the **virtual screen**. |
| Always VR | Head-tracked camera everywhere |
| Always screen | Game shown only on the virtual screen |

| Key | Function |
|---|---|
| F8 | Recenter (sit normally, look straight ahead) |
| F9 | Switch mode: Automatic → Always VR → Always screen |
| Headset button (e.g. hold the Meta button) | Recenter, if the runtime reports it to games |

## Settings (`ktvr.ini`)

| Key | Meaning |
|---|---|
| `Mode` | 0 = automatic, 1 = always VR, 2 = always screen |
| `ScreenDistance`, `ScreenWidth` | Distance and width of the virtual screen in meters |
| `RecenterOnFirstDrive` | 1 = recenter automatically when you first start driving |
| `WorldScale` | World too big or too small? Try 0.9 or 1.1 |
| `PositionalTracking` | 1 = leaning is tracked, 0 = rotation only |
| `SyncedAFR` | 1 = both eyes show the same moment in time |
| `SyncedAFRRightFactor` | 0.001 (minimum). Smaller values are raised automatically, otherwise the game treats every second frame as paused and stage times and replays run at half speed. |
| `FlipOffsetSign` | 1 if the image looks cross-eyed or distant objects appear double |
| `MirrorLeftOnly` | 1 = desktop window shows only the left eye (no flicker) |
| `RecenterKey`, `ToggleKey` | Virtual key codes, default F8 (0x77) and F9 (0x78) |
| `VerboseLog` | 1 = detailed log |

## Known limitations

- **Frame rate:** KTVR uses alternate-frame rendering, one eye per game frame. 90 Hz in the headset therefore means 180 FPS in game. Lower the headset refresh rate (72/80 Hz) or the resolution if needed.
- **HUD** is drawn into the image and appears identical in both eyes, so it seems very far away. Hide it in game if it bothers you.
- **TAA, motion blur and eye adaptation** compare consecutive frames, which belong to different eyes with AFR. That causes ghosting, so turn them off.
- **DirectX 11 only.**
- **Offline only.** Like many mods, KTVR hooks into the running game. Your game files are never changed, and closing the game undoes everything.

## Troubleshooting

The game folder gets a `ktvr.log` file. Please attach it to any bug report (the log is in German, that's fine).

| Symptom | Cause / fix |
|---|---|
| No `ktvr.log` | DLL not loaded: wrong folder, or the Linux launch option is missing |
| "Symbol nicht gefunden" | Unknown game version, please report the name from the log |
| "xrCreateInstance … Fehler" | No OpenXR runtime active. Set SteamVR or the Meta app as the OpenXR default |
| "gehoert zu keinem D3D11-Geraet" | Game runs in DX12, switch to DX11 |
| Cross-eyed image, distant objects double | `FlipOffsetSign=1` |
| World too big or too small | Adjust `WorldScale` |
| Stage times unrealistically fast, replays in fast motion | Make sure `SyncedAFRRightFactor` is not 0 (default 0.001) |
| Game freezes or runs in slow motion | `SyncedAFR=0` |
| Cockpit "floats" against the landscape | Please report with `VerboseLog=1` |
| Black headset, game runs | Game GPU differs from headset GPU (warning in log), or the session did not start |

---

## How it works

| Part | Implementation |
|---|---|
| Loading | A `dinput8.dll` proxy next to the game. WRC9.exe imports only `DirectInput8Create` from it, which is forwarded to the real system DLL, so wheels and controllers keep working. |
| Engine access | WRC9.exe exports its engine functions with full C++ names. KTVR resolves them with `GetProcAddress`, without byte signatures or fixed addresses, which is why the Steam and Epic builds both work. |
| Camera | Hook on `ViewContext::InitFromCamera`, only for calls from `Renderer::DoUpdate` (main view). The view matrix is multiplied by the eye pose, and the projection gets the headset's asymmetric frustum. |
| Cockpit and culling | Hook on `ViewContext::SetProjection`. `RenderLoop::RestoreAfterCulling` and the cockpit "front pass" otherwise build their own projections. They are recognized by the eye view matrix and adjusted too, keeping depth terms and the game's TAA jitter. |
| Driving detection | The engine's cockpit pass (`RenderLoop::SetupZFrontViewContext`) is active and the time factor is not 0 (pausing sets it to 0). |
| Stereo | Alternate-frame rendering: left and right eye on alternating game frames. With `SyncedAFR`, `GameContext::PushTimeFactor` advances the world by almost two frames on the left frame and almost not at all on the right frame, so both eyes see the same moment at normal overall game speed. |
| Output | Hook on `IDXGISwapChain::Present`/`Present1`: back buffer → OpenXR swapchain of the matching eye (or a quad layer for the virtual screen). `xrWaitFrame` paces the game. |

## Building

The build downloads MinHook and the OpenXR SDK automatically.

### Windows (Visual Studio 2022)

Requirements: Visual Studio 2022 with "Desktop development with C++", CMake ≥ 3.20, Git.

```bat
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Output: `build\Release\dinput8.dll` and `build\Release\ktvr.ini`.

### Linux (cross-compile with MinGW-w64)

```bash
# Fedora
sudo dnf install mingw64-gcc-c++ mingw64-winpthreads-static cmake git
# Debian/Ubuntu
sudo apt install mingw-w64 cmake git
# Arch
sudo pacman -S mingw-w64-gcc cmake git

cmake -B build-mingw -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-mingw -j
```

Output: `build-mingw/dinput8.dll` (runtime statically linked, no extra DLLs needed). Optional: `x86_64-w64-mingw32-strip build-mingw/dinput8.dll` makes it much smaller.

### Project structure

```
src/dllmain.cpp     dinput8 proxy, startup
src/engine.cpp      engine hooks (camera, projection, frame, present, mode detection)
src/xr_runtime.cpp  OpenXR session, swapchains, frame pacing, virtual screen
src/vrmath.h        matrices and quaternions in engine convention
src/common.cpp      log and ktvr.ini
```

## Roadmap

1. **True stereo instead of AFR:** render the scene twice per game tick, halving the required frame rate.
2. **HUD as its own layer:** redirect the HUD pass into a separate render target and show it as a quad layer.
3. **DX12 support** via `XR_KHR_D3D12_enable`.

## License

KTVR is released under the [MIT License](LICENSE).
Third-party components: [MinHook](https://github.com/TsudaKageyu/minhook) (BSD-2-Clause) and the [OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK) (Apache 2.0). Their license texts are included in the release download.

## Support

KTVR is free. If you enjoy it, you can [buy me a coffee](https://buymeacoffee.com/tridriver). Bug reports with your `ktvr.log` help just as much. Thank you!
