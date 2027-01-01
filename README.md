# Ignition RTX Remix
<img width="1920" height="1200" alt="trex_Screenshot_2026 07 28_-_11 55 40 81" src="https://github.com/user-attachments/assets/0cdbdf90-d828-45de-a9fe-5c2c82a40b37" />
<img width="1920" height="1200" alt="trex_Screenshot_2026 07 28_-_11 56 51 28" src="https://github.com/user-attachments/assets/fd6366f0-4645-402b-bb8f-41c47a961069" />
<img width="1920" height="1200" alt="trex_Screenshot_2026 07 28_-_11 58 21 09" src="https://github.com/user-attachments/assets/1feb3fc0-072e-4163-9a6c-38f60a1ab799" />
<img width="1920" height="1200" alt="trex_Screenshot_2026 07 28_-_12 01 08 80" src="https://github.com/user-attachments/assets/3da82abb-a8ca-4038-8797-4b5569a0f497" />

An [RTX Remix](https://github.com/NVIDIAGameWorks/rtx-remix) compatibility mod for **Ignition**
(Unique Development Studios, 1997), 3dfx version (`Ign_3dfx.exe`).

Ignition transforms and rasterizes everything itself and hands Glide finished screen-space
triangles, so Remix normally has no 3D scene to path trace. This mod is a `d3d9.dll` proxy that
hooks the game's renderer while geometry is still in object space. It submits the meshes to
Remix with real world, view and projection transforms and keeps the game's 2D HUD on top.

```
Ign_3dfx.exe -> glide2x.dll (nGlide) -> d3d9.dll (this mod) -> d3d9_remix.dll (RTX Remix) -> .trex\
```

## Features

**Graphics**
- Path traced tracks, cars, sprites and effects with the game's own textures and texture animations
- Culling disabled: the entire track is always rendered (`WholeTrack`), with merged draw calls (`MergeTrack`). Set `MergeTrack=0` to capture individual track meshes
- Generated smooth normals with a configurable crease angle (`SmoothNormals`, `SmoothAngleDegrees`), and closed gaps between track pieces
- Support for replacing props that are baked into the tracks: trees, palms, cacti, jungle plants, traffic cones, street lights and start gates (`ReplaceProps`)
- Water with moving waves, floating boats and foam on the Caribbean track, if the installed mod has it (`WaterWaves`)
- Higher frame rate than the original 36 fps, at the same game speed (`RenderRateMultiplier`)
- Smooth motion of cars, camera and moving objects at any frame rate, with even frame times and less input lag (`SmoothMotion`)
- Two chase cameras behind the car. Press Tab during a race to switch between them and the original camera (`Camera`)
- Fixed wheels sinking into the road and clipping through the car body (`GroundLift`, `BodyLeanLimit`)

**HUD and menus**
- Correct aspect ratio on any screen (`CorrectAspect`) and a widescreen HUD (`HudCorners`)
- Path traced main menu and car selection (`MenuScene`)
- HDR support with Remix Plus when the HUD is tagged as UI (`HdrLayer`)
- Optional HUD filtering (`SmoothUI`)
- Settings menu with F4. Changes apply right away and are only written to `remix-comp-proxy.ini` with the "Save to ini" button

**Time of day and weather**
- Two new screens before a race, in the style of the game's menu: time of day (day, sunset, night) and weather (default, clear, fog, storm). Both start on the game's default (`SelectScreen`)
- Car headlights and tail lights at night, in fog and in storms (`Headlights`)
- Realistic rain that is lit by the time of day and the headlights. The original raindrops are available as an option (`OriginalRain`)
- The sky follows the game's own weather: thunderstorms in Canada, snow in Austria, wind in the USA. The Caribbean, Brazil and Japan get a passing thunderstorm (`Storm_<level>`)
- Weather presets for every track and the menu, for the Numos sky of Remix Plus
- Built-in sky with sun, moon, stars, clouds and fog for standard RTX Remix, or when Numos is switched off (`BuiltInSky`)

**Audio**
- Fixed audio stutter (`SteadySound`)
- Soundtrack from the `MUSIC` folder of the GOG version instead of a CD (`Music`, `MusicVolume`)

## Requirements

- Ignition (tested with the GOG version; you must own the game, no game files are included)
- [RTX Remix runtime](https://github.com/NVIDIAGameWorks/rtx-remix/releases). I recommend
  [Remix Plus](https://github.com/RemixProjGroup/dxvk-remix/releases) for the Numos sky implementation. Standard RTX Remix works too and uses the mod's built-in sky
- [nGlide](https://www.zeus-software.com/downloads/nglide) 3dfx Glide wrapper (not included, install it from the official site)
- An RTX GPU

## Installing

1. Install the RTX Remix runtime to the game folder.
2. Rename the RTX Remix `d3d9.dll` to `d3d9_remix.dll`.
3. Extract the 3dfx patch to the game folder: [ign_3dfx2.zip](http://web.archive.org/web/19981203075024/http://www.uds.se:80/ignition/ign_3dfx2.zip)
4. Install nGlide: download it from the [official site](https://www.zeus-software.com/downloads/nglide), run the nGlide setup and click Install.
5. Extract the archives from the **Releases** page to the Ignition folder. The first one is the mod itself. The remastered cars and the remastered environment are separate and optional, and each works without the other.
6. Go to the `BALTAZAR\DATA` folder.
7. Make backup copies of `DEFAULT2.PSQ` and `TEST2.PFM` and rename the files `DEFAULT.PSQ` and `TEST.PFM` respectively.
8. Set graphics options via the nGlide Configurator (Start menu > nGlide > nGlide Configurator).
9. Add `rtx.sceneScale = 0.2176` to `rtx.conf`. One metre is 21.76 units in this game. Also add `exposeRemixApi = True` to `.trex\bridge.conf`. The Numos sky needs it for time of day and weather, the built-in sky for darker nights and storms. For less input lag also add `presentSemaphoreMaxFrames = 1` there; by default up to three finished frames can wait in line. If the mod has water, also add `rtx.animatedWaterTextures = 0x273EC9136142E75B` to `rtx.conf`, which makes the small ripples move. If the mod has clouds, add `rtx.particles.skyAmbientScale = 1.8` to `rtx.conf`, which gives them their full brightness with the Numos sky.
10. Start the game via `Ign_3dfx.exe`. Press F4 to change settings.

## Building

Requires Visual Studio 2022 with the C++ x86 toolset and a Windows 10/11 SDK.

```bat
build.bat
```

The output is `build\bin\release\d3d9.dll` plus `remix-comp-proxy.ini`. Use `build.bat debug` for a debug build.

## Project layout

```
src/comp/modules/ignition_inject.*   Ignition renderer hooks and Remix submission
src/comp/game/                       Ignition addresses and structures
src/comp/, src/shared/               remix-comp-proxy framework
deps/                                Vendored dependencies
assets/remix-comp-proxy.ini          Default configuration
```

## Credits

Built on the remix-comp-proxy framework by [xoxor4d](https://github.com/xoxor4d) and
[kim2091](https://github.com/kim2091), from the
[Vibe Reverse Engineering](https://github.com/Ekozmaster/Vibe-Reverse-Engineering) toolkit.
Third-party components and their licenses are listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## License

MIT. See [LICENSE](LICENSE).
