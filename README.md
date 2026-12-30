<p align="center"><a href="https://paypal.me/Ducvd89"><img src=".github/donate/buy-me-a-claude-token.svg" alt="Buy me a Claude token" height="48"></a></p>

<h1 align="center">Metaphor-Android</h1>

<p align="center">
  <b>Metaphor: ReFantazio on Android</b>, for Snapdragon (Adreno) phones and handhelds.<br>Tested on the AYN Thor and AYANEO Pocket DMG. Experimental.
</p>

<p align="center">
  <a href="https://github.com/ducvd89/metaphor-android/releases/latest"><img src="https://img.shields.io/github/v/release/ducvd89/metaphor-android?label=download&color=c8324f" alt="Latest release"></a>
  <img src="https://img.shields.io/badge/GPU-Adreno%20740%20(tested)-d6a64a" alt="Adreno 740 tested">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--or--later-blue" alt="GPL-3.0-or-later"></a>
</p>

An unofficial port of the PS4 version (CUSA47038, update 1.09). The game's CPU instructions are translated to ARM64 once, on your device, before the first start. Its graphics are drawn with Vulkan.

**You need your own copy of the game, already decrypted.** There are no game files or keys here, the app does not decrypt anything, and there is no help with getting them.

<table align="center">
  <tr>
    <td align="center" width="50%"><img src=".github/screenshots/thor-town.jpg" alt="A town at night on the AYN Thor"><br><sub>AYN Thor</sub></td>
    <td align="center" width="50%"><img src=".github/screenshots/thor-graphics.jpg" alt="The graphics settings over a battle on the AYN Thor"><br><sub>AYN Thor, graphics settings during a battle</sub></td>
  </tr>
  <tr>
    <td align="center"><img src=".github/screenshots/pocket-dmg-battle.jpg" alt="A battle filling the AYANEO Pocket DMG's screen"><br><sub>AYANEO Pocket DMG, native output</sub></td>
    <td align="center"><img src=".github/screenshots/pocket-dmg-town.jpg" alt="A town square filling the AYANEO Pocket DMG's screen"><br><sub>AYANEO Pocket DMG, native output</sub></td>
  </tr>
</table>

<p align="center"><sub>Taken from test builds shortly before 1.0.0.</sub></p>

## What you need

- An arm64 device with a Snapdragon processor and an Adreno GPU. Tested on the AYN Thor (Snapdragon 8 Gen 2) and the AYANEO Pocket DMG (Snapdragon G3x Gen 2, 12 GB RAM). Other devices are untested.
- Your own decrypted dump of the game (CUSA47038) **with update 1.09**, and the add-ons if you have them: extracted folders, or the PKG files made from your dump. Retail PKGs are encrypted and are refused.
- Free space for the game, about 42 GB with the update and all add-ons. Unpacking PKGs needs about as much again.

## Install

1. Install the APK from [Releases](https://github.com/ducvd89/metaphor-android/releases/latest).
2. Start the app and choose the folder with your dump.
3. Build the CPU instructions when the app asks. This took 9 minutes on the Pocket DMG. Connect the charger.
4. Start the game.

**Updating:** install over the old version, or use **App update** in the menu. Do not uninstall, that deletes your saves unless you have a backup or a save folder.

**Menu:** press Back.

## Features

- **Output resolution**: native fills your screen, whatever its shape. Menus keep their proportions and videos stay 16:9. The default is 1080p.
- **Graphics options** that apply while you play: render resolution, upscaler (TAA upscaling, GSR 2 or FSR 3.1), SMAA or TAA, sharpening, textures, effects, distant models and the FPS limit.
- **Frame generation**: Bloodframe, with your own `Lossless.dll`. Without it, framegen will run on Mako-FG.
- **Button pictures** in PlayStation, Xbox or Nintendo style, changed while you play.
- **Day-by-day guide** on the second screen or over the game. It follows the game's date. **Prepare the day guide** downloads [PowerPyx's walkthrough](https://www.powerpyx.com/metaphor-refantazio-100-walkthrough/) and keeps it on your device only; or import your own. None is included.
- **Battle guide**: the enemies you face, read from your own game.
- **Saves**: automatic backups, export and import, and a save folder of your choice.
- **Pause**: the game stops when you leave the app and waits for you.
- **Cheats**, all off until you turn them on: more EXP and Archetype EXP, maximum money and MAG. What you gain is saved with the game.
- **Turnip GPU driver** included; you can install others from the menu.

## Known issues

- Large town areas run at about 23 to 30 fps on both test devices. A lower render resolution helps only a little there.
- The game has not been played from start to end with this port. Save often.
- With native output on screens that are not 16:9, a few pieces of the interface can sit slightly off. 4:3, 20:9 and the Pocket DMG's 31:27 were looked at, others were not.
- On devices with 12 GB of memory Android can close the game when other apps use a lot. Close them first.
- The save folder and the app's own update are new and have had little testing. Keep a backup of saves you care about.

Report problems in [Issues](https://github.com/ducvd89/metaphor-android/issues) with your device, GPU driver and what you did. Never attach game files, PKG files or keys.

## Build it yourself

On an Apple Silicon Mac with JDK 17, the Android SDK (platform 35, build-tools 35.0.0), NDK 29, and Homebrew's cmake, ninja, glslang, pkg-config, boost and robin-map.

```bash
git clone --recursive https://github.com/ducvd89/metaphor-android
tools/mt/build-recomp-android.sh   # the tool that builds the CPU instructions on the device
tools/mt/build.sh                  # the runtime
tools/mt/build-apk.sh              # the app
```

The patches in `gpu/patches/fsr-vulkan` go onto the `fsr-vulkan` submodule first. Not in this repository: [Bloodframe](https://github.com/ducvd89/bloodframe), the [ps4-pkg-tools](https://github.com/xXJSONDeruloXx/ps4-pkg-tools) source and the Turnip driver. [docs/mt/build.md](docs/mt/build.md) and the head of each script say where they go. An app you sign yourself cannot be updated by the releases here.

| Folder | What is in it |
|---|---|
| `src` | the system services the game calls: files, threads, sound, input, saves |
| `cpu`, `tools/recomp` | the translator and what its output runs on |
| `gpu` | graphics: shader translator, Vulkan renderer, upscalers |
| `tools/mt` | the Android app and the build scripts |
| `docs/mt` | technical notes |

## Credits and licence

By ducvd89 (ducvd89@gmail.com), built on [Bloodborne-Android](https://github.com/ducvd89/Bloodborne-Android). 

Thank for deadinside28 — https://github.com/deadinside28/bloodborne_pc

Also uses [shadPS4](https://github.com/shadps4-emu/shadPS4), [FEX](https://github.com/FEX-Emu/FEX), [LLVM](https://llvm.org), [Mesa](https://gitlab.freedesktop.org/mesa/mesa) Turnip in [StevenMXZ's build](https://github.com/StevenMXZ/Adreno-Tools-Drivers), [libadrenotools](https://github.com/bylaws/libadrenotools), [Snapdragon GSR](https://github.com/SnapdragonStudios/snapdragon-gsr), [AMD FidelityFX](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK), lsfg-vk, ps4-pkg-tools and the MAKO-FG model. The full list with licences is in the app under Licenses, in [NOTICE](NOTICE) and in [THIRD_PARTY_LICENSES.txt](tools/android/frontend/THIRD_PARTY_LICENSES.txt).

Licensed [GPL-3.0-or-later](LICENSE), with [additional terms](ADDITIONAL_TERMS.md) for bbport's code; third-party parts keep their own licences. The APK includes the MAKO-FG model (CC BY-NC 4.0), so **the APK may not be used commercially**. Not affiliated with or endorsed by ATLUS, SEGA, Sony, Qualcomm or the developers of Lossless Scaling. All trademarks belong to their owners.
