# Ignition RTX Remix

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

- Object-space geometry injection with the game's textures, palettes and animated texture frames
- Sprites and coloured (untextured) triangles
- Smoothed vertex normals (Ignition has none), across the joints between pieces of the track too, with a configurable crease angle
- Slits between pieces of the track that do not quite meet are closed, so no sky shines through
- Wheels lifted out of the road surface, which the original depth-bucket renderer hid
- Render rate unlocked from the 36 Hz logic tick (game speed unchanged)
- HUD and menus kept, world raster suppressed
- Correct aspect ratio on any screen: the 3D view widens, the menus stay 4:3, and the circles that open and close over the picture cover all of it
- Race HUD in the corners of a wide screen (`HudCorners=0` keeps it inside the 4:3 image)
- Car bodies held off their own tyres when they lean (`BodyLeanLimit=0` leans them as far as the game does)
- The Beetle's whip aerial, lines and a flat ball in the original, drawn as a solid rod and ball
- Path traced menu: the race playing behind it, originally a 17 fps recording of flat triangles, is rebuilt in 3D and moves at the full frame rate, and so are the cars in the car selection, while their buttons stay the flat 2D of the game (`MenuScene=0` plays the recording)
- Sound without the hitches of a missing music CD and of slow frames (`SteadySound=0` leaves it to the game)
- The music, from the `MUSIC` folder of the GOG version instead of a CD (`Music`, `MusicVolume`)
- Canada's rain, lines in the original, drawn as thin strips, and its lightning bolts give light
- Weather with Remix Plus: the sky follows the game's own weather (Canada's thunderstorm, Austria's snow, the wind in the USA), every level and the menu have a preset of their own, and the Caribbean, Brazil and Japan get a passing thunderstorm that the game never had. A race begins in the weather of its level, and changes on the way fade (`[Weather]` in `remix-comp-proxy.ini`)
- Trees, palms, cacti, jungle plants, traffic cones, street lamps and start gates can be replaced, though the game has them baked into its tracks (`ReplaceProps`)
- Front wheels are drawn as one shape and turned, instead of a new shape for every steering angle, so a replacement mod needs one entry for each
- The whole track is drawn at all times (`WholeTrack`), joined into a few hundred draws instead of 1500 to 2700 (`MergeTrack`). Whatever a mod replaces stays a mesh of its own; set `MergeTrack=0` while capturing to get single pieces of the track
- HDR with Remix Plus also where the HUD is marked as UI (`HdrLayer`)
- Smoothed HUD and menus: soft or following the edges (`SmoothUI`)
- F4 opens a menu with every option of `remix-comp-proxy.ini`, most of which take effect at once

## Requirements

- Ignition (tested with the GOG version; you must own the game, no game files are included)
- [RTX Remix runtime](https://github.com/NVIDIAGameWorks/rtx-remix/releases). I recommend
  [Remix Plus](https://github.com/RemixProjGroup/dxvk-remix/releases) for the Numos sky implementation
- [nGlide](https://www.zeus-software.com/downloads/nglide) 3dfx Glide wrapper (not included, install it from the official site)
- An RTX GPU

## Installing

1. Install the RTX Remix runtime to the game folder.
2. Rename the RTX Remix `d3d9.dll` to `d3d9_remix.dll`.
3. Extract the 3dfx patch to the game folder: [ign_3dfx2.zip](http://web.archive.org/web/19981203075024/http://www.uds.se:80/ignition/ign_3dfx2.zip)
4. Install nGlide: download it from the [official site](https://www.zeus-software.com/downloads/nglide), run the nGlide setup and click Install.
5. Extract the mod archive from the **Releases** page to the Ignition folder.
6. Go to the `BALTAZAR\DATA` folder.
7. Make backup copies of `DEFAULT2.PSQ` and `TEST2.PFM` and rename the files `DEFAULT.PSQ` and `TEST.PFM` respectively.
8. Set graphics options via the nGlide Configurator (Start menu > nGlide > nGlide Configurator).
9. Add `rtx.sceneScale = 0.2176` to `rtx.conf`. One metre is 21.76 units in this game. For the weather, which needs Remix Plus, also add `exposeRemixApi = True` to `.trex\bridge.conf`.
10. Set options for increased refresh rate (default 2x speed) or smoothed normals (default on) in `remix-comp-proxy.ini`.
11. Start the game via `Ign_3dfx.exe`.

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
