# XRSpades [![Build status](https://github.com/Detank2002/xrspades/actions/workflows/ci.yml/badge.svg)](https://github.com/Detank2002/xrspades/actions/workflows/ci.yml) [![Latest release](https://img.shields.io/github/release/Detank2002/xrspades.svg)](https://github.com/Detank2002/xrspades/releases/latest)

XRSpades is [ZeroSpades](https://github.com/Fran6nd/zerospades) with VR:
play Ace of Spades in a headset on PC (OpenXR) or standalone on a Meta Quest 3,
on the same servers as everyone else. Everything else is ZeroSpades as Fran6nd
makes it; XRSpades follows its `vulkan-2` branch. XRSpades was called
ZeroSpades X until 0.5.0; ZeroSpades X updates itself to XRSpades.

[Download](https://github.com/Detank2002/xrspades/releases/latest) — Community: [BuildAndShoot](https://buildandshoot.com) - [aloha.pk](https://aloha.pk)

## What XRSpades adds
* **VR on PC**: tick **VR Headset** in the launcher's Graphics tab (Vulkan, any
  OpenXR runtime: SteamVR, Meta Link, ...). Tracked head and hands, the gun in
  your hand, a wrist menu. See [VR.md](VR.md).
* **Meta Quest 3, standalone**: the `quest3.apk` from a release, sideloaded
  (`adb install -r XRSpades-<version>-quest3.apk`). It installs over the
  earlier ZeroSpades VR / XRSpades builds and keeps your settings.
* **Training**, on your own machine, no server needed:
  * **Tutorial**: a course to learn the controls (VR or not): the range,
    digging, building and grenades. A ping shows where to go next, and a
    checklist and timer track your progress (with extra steps in a headset).
  * **Aim training**: 60-second scenarios in an arena of their own. Gridshot,
    Flick, Tracking, Strafe duel and Long range, with a rifle, SMG or shotgun.
    A countdown, the clock, kills, accuracy and score on screen, results at
    the end with headshots and time to kill, and your best scores kept.
    Targets can be outlined. Jump (A in VR) goes again.
  * Ammo, grenades and blocks never run out in either.
* **Everyone sees VR players**: on servers running `Server/vr_presence.py`,
  VR players' heads, hands and guns are drawn for every XRSpades player,
  on a monitor or in a headset.
* **macOS** builds have no VR (there is no OpenXR runtime there), but they
  draw other players' VR like the rest.

### Updating
The game checks for a new release at startup. The Windows (x64, x86) and
Linux x64 packages update themselves: click **Update Now** (or the banner at
the top of the menu), keep playing in the menu while it downloads, then click
the banner to restart into the new version. Your settings, mods and demos are
kept. A package is installed only if the release's `SHA256SUMS` carries the
release key's signature (`SHA256SUMS.sig`) and the package matches its sum.
The game needs to be able to write to its own folder (on Linux, run it from
that folder); otherwise, and on macOS, Nix and the Quest, the banner opens the
release page to download it by hand.

Releases are tags (`v0.3.0`, ...). The `zerospadesx` branch is rebased onto
upstream's `vulkan-2` before each release, so its history is rewritten then;
build from a tag if you want a fixed point.

## What is OpenSpades?
[OpenSpades](https://github.com/yvt/openspades) is a compatible client of [Ace Of Spades](https://en.wikipedia.org/wiki/Ace_of_Spades_(video_game)) 0.75.

* Can connect to a vanilla/[pyspades](https://code.google.com/archive/p/pyspades)/[PySnip](https://github.com/NateShoffner/PySnip)/[piqueserver](https://github.com/piqueserver/piqueserver)/[SpadeX](https://github.com/SpadesX/SpadesX) server.
* Uses OpenGL/AL for better experience.
* Open source, and cross platform.

## Ok but what the heck is ZeroSpades?
ZeroSpades is a fork of OpenSpades with extra features and many improvements/fixes,
by Fran6nd and its contributors (the list below is theirs).

Some of the most important changes are:

* Demo recording/playback (credits to Fran6nd).
* Pie menu (credits to Fran6nd).
* In-game Hit detection debugger (credits to BR).
* Improved firstperson weapon animations (credits to PTrooper).
* More thirdperson animations.
* Weapon charms/keychains support.
* Configurable left-handed viewmodel.
* Viewmodel position presets (Default, Balanced, Minimal).
* Firstperson playermodels (torso & legs).
* Classic firstperson viewmodel.
* Dynamic playermodels based on weapon class.
* Dead player corpse and falling blocks physics.
* Configurable ragdoll removal.
* Physically-based lighting for models.
* Smooth interpolation for player orientations.
* Killstreak sounds (needs [Killsounds.pak](https://github.com/zerospades/zerospades-paks/raw/refs/heads/main/(SFX)%20Killsounds.pak))
* Extended block color palette.
* Configurable alive player counter.
* HUD hotbar displaying selectable tools.
* HUD health bar with damage animation.
* Configurable crosshair and scope.
* Configurable HUD color and safe zone.
* Player names while on spectator mode.
* Teammate names added to the minimap.
* Damage dealt to players shown as floating damage numbers.
* Client-side hit analyzer (showing hit player name, distance, and body part).
* Player statistics such as: hit accuracy, kill/death ratio, kill streak, number of melee/grenade kills, and blocks placed.
* Killfeed icons with kill indicators (non-scoped, in-air) and domination tracking.
* Multiple sensitivity scaling presets (Quake, Source, Valorant, etc.)
* Same fog tint/color as the classic client (openspades applies a [bluish tint](https://github.com/yvt/openspades/blob/v0.1.3/Resources/Shaders/Fog.vs#L27) to the fog).
* Demo recording compatible with [aos_replay](https://github.com/BR-/aos_replay) format.

-- And a lot of other things that I forgot to mention here.

## Demo Recording & Playback

ZeroSpades supports recording and playing back gameplay demos using a format compatible with [aos_replay](https://github.com/BR-/aos_replay).

### Recording

Record gameplay from the command line:

```bash
# Record demos to mydemo_1.dem, mydemo_2.dem, etc. (one per game/map)
openspades aos://server:port --record mydemo
```

Demos are saved with a numeric suffix for each game joined during the session.

### Playback

Play back demos directly in ZeroSpades:

```bash
# Play a demo file
openspades /path/to/demo.dem

# Or with the explicit flag
openspades --replay /path/to/demo.dem
```

Demos can also be played back using the external [aos_replay](https://github.com/BR-/aos_replay) tool.

## How to Build

Every build starts the same way. Clone with the submodules; the bundled
OpenAL Soft and vcpkg live there:
```bash
git clone --recurse-submodules https://github.com/Detank2002/xrspades
cd xrspades
```
Forgot `--recurse-submodules`? Run `git submodule update --init --recursive`.

The build makes the game's paks in `build/Resources`; on Linux and macOS it
also downloads the non-GPL ones (needs internet). Start the game from the
`build` folder so it finds them.

### Linux — Arch (and Arch-based: EndeavourOS, CachyOS, Manjaro)
```bash
sudo pacman -S --needed base-devel cmake ninja git \
  sdl2-compat sdl2_image glew freetype2 curl libogg opus opusfile zlib \
  vulkan-headers vulkan-icd-loader glslang spirv-cross openxr jsoncpp
cmake -S . -B build -G Ninja -D CMAKE_BUILD_TYPE=Release
cmake --build build
cd build && ./bin/zerospades
```
On an older Arch without `sdl2-compat`, use `sdl2` instead.

### Linux — Ubuntu 24.04
Ubuntu doesn't package the SPIRV-Cross library the Vulkan renderer needs,
so get it from LunarG's Vulkan SDK repository (it also brings `glslang`):
```bash
sudo apt-get install -y build-essential cmake ninja-build git wget \
  libsdl2-dev libsdl2-image-dev libglew-dev libfreetype6-dev \
  libcurl4-openssl-dev libogg-dev libopus-dev libopusfile-dev zlib1g-dev \
  libopenxr-dev libjsoncpp-dev
wget -qO- https://packages.lunarg.com/lunarg-signing-key-pub.asc | sudo tee /etc/apt/trusted.gpg.d/lunarg.asc
sudo wget -qO /etc/apt/sources.list.d/lunarg-vulkan-noble.list https://packages.lunarg.com/vulkan/lunarg-vulkan-noble.list
sudo apt-get update && sudo apt-get install -y vulkan-sdk
cmake -S . -B build -G Ninja -D CMAKE_BUILD_TYPE=Release
cmake --build build
cd build && ./bin/zerospades
```
VR needs `libopenxr-dev` and `libjsoncpp-dev`. Without them the game still
builds, with VR off.

### Linux — Nix
```bash
nix build
```

### Windows (x64)
Install [Visual Studio 2022](https://visualstudio.microsoft.com/) with
"Desktop development with C++", [Git](https://git-scm.com/) and the
[Vulkan SDK](https://vulkan.lunarg.com/sdk/home). Then, in a
"Developer PowerShell for VS 2022" in the `xrspades` folder:
```powershell
vcpkg\bootstrap-vcpkg.bat
cmake -S . -B build -A x64 `
  -D CMAKE_TOOLCHAIN_FILE=vcpkg\scripts\buildsystems\vcpkg.cmake `
  -D VCPKG_TARGET_TRIPLET=x64-windows-static
cmake --build build --config Release --parallel
cd build; .\bin\Release\ZeroSpades.exe
```
vcpkg builds the other libraries during the first configure. That takes a
while once, then it's cached. For 32-bit, use `-A Win32` and
`x86-windows-static`.

### macOS (Apple Silicon)
Needs Xcode's command line tools and [Homebrew](https://brew.sh):
```bash
brew install cmake ninja molten-vk vulkan-headers glslang
vcpkg/bootstrap-vcpkg.sh
cmake -S . -B build -G Ninja \
  -D CMAKE_BUILD_TYPE=Release \
  -D CMAKE_TOOLCHAIN_FILE=vcpkg/scripts/buildsystems/vcpkg.cmake \
  -D VCPKG_TARGET_TRIPLET=arm64-osx \
  -D VCPKG_OVERLAY_TRIPLETS=cmake/triplets \
  -D CMAKE_OSX_ARCHITECTURES=arm64 \
  -D CMAKE_OSX_DEPLOYMENT_TARGET=12.0
cmake --build build
```
On an Intel Mac, use `-D VCPKG_TARGET_TRIPLET=x64-osx` and
`-D CMAKE_OSX_ARCHITECTURES=x86_64`.

### If the build stops
* **`spirv-cross not found`**: install SPIRV-Cross (Arch: `spirv-cross`;
  Ubuntu: the Vulkan SDK, as above). The Vulkan renderer can't run
  without it.
* **`glslangValidator not found`**: install `glslang` (Arch) or the Vulkan SDK.
* **`OpenXR VR: DISABLED`**: not an error. Install `openxr` and `jsoncpp`
  (Ubuntu: `libopenxr-dev libjsoncpp-dev`) if you want VR.
* **Anything about `openal-soft` or `vcpkg` missing**: the submodules weren't
  cloned. See the top of this section.
* **Changed a setting or installed a package and it still fails?** Delete
  the `build` folder and configure again.

### Tests
The VR unit tests and the Training server's test, under CTest (no GPU or
headset needed):
```bash
cmake --build build --config Release --target zs_tests
ctest --test-dir build -C Release --output-on-failure
```

### Quest 3 APK
See [VR.md](VR.md), "The Quest build": an Android build of `libmain.so`, then
`android/build-apk.ps1` (Windows) or `android/build-apk.sh` (Linux, as CI does).

## Tested Platforms
* x86-64, EndeavourOS, Ryzen 7 7700X, RX9070XT, 32G RAM
* ARM64, macOS 26.4.1, Apple Silicon M4, Integrated GPU, 24 GB RAM
* riscv64, Ubuntu 24.04 LTS, SIFIVE P550, RX6700XT, 8G RAM
* riscv64, Ubuntu 25.10 LTS, QEMU RVA23, No GPU, 12G RAM

## Troubleshooting
For troubleshooting and common problems see [TROUBLESHOOTING](TROUBLESHOOTING.md).

## Credits and licensing
XRSpades is built on [ZeroSpades](https://github.com/Fran6nd/zerospades)
by Fran6nd, which is a fork of [OpenSpades](https://github.com/yvt/openspades)
by yvt and its contributors. Please see the file named LICENSE.

Thanks to ATELSA for VR testing and ideas, and to Serius_Sim and siecvi for
the zombie models (from [zerospades-userskins](https://github.com/zerospades/zerospades-userskins)).

Note that other assets including sounds and models are not open source.
