# RTX Remix for Boiling Point (experimental)

`d3d9.dll` that lets [NVIDIA RTX Remix](https://github.com/NVIDIAGameWorks/rtx-remix) path trace the game. Remix needs
the camera and object positions in a form this game never sends. This DLL reads them from the game's shader constants
and passes them on, together with the sun and a signal for where the HUD starts. Details are at the top of `d3d9.c`.

This is a prototype, tested on one PC with Remix 1.6.1 and the Unofficial Patch, at 1280x720. Expect defects.

**Downloads**

- This project: [releases](https://github.com/vincentcarree-dotcom/boiling-point-rtx-remix/releases)
- RTX Remix from NVIDIA, needed as well (use 1.6.1): https://github.com/NVIDIAGameWorks/rtx-remix/releases

> **AI use:** the code and documentation were largely written with Claude, an AI model from Anthropic, which also did most
> of the testing. The code has not had an independent review. Be critical of it, and use it at your own risk on a copy of
> the game.

The Xbox controller mod for the same game is a separate project and not needed here.

## Install

You need the game (tested with the Unofficial Patch 2), a graphics card that RTX Remix supports, and about 5 GB of space
for a copy of the game. The game and NVIDIA's files are not included here.

1. Copy the whole game folder, the one with `Xenus.exe`, to a new place. Do everything below in the copy, so your normal
   installation stays as it is.
2. Download `rtx-remix-for-x86-games-release-remix-1.6.1.zip` from
   [NVIDIA's releases](https://github.com/NVIDIAGameWorks/rtx-remix/releases) and unpack it into the copy, next to
   `Xenus.exe`. Other versions are not tested.
3. Rename the `d3d9.dll` you just unpacked to `d3d9_remix.dll`.
4. Unpack `BoilingPoint-RTXRemix` (the zip of this project) into the same folder. It adds `d3d9.dll`, `rtx.conf` and
   `.trex\bridge.conf`.
5. Open `GAME.INI` in the copy with Notepad and set these. Only these settings are tested. With the intro videos on
   (`DISABLEAVIPLAYER=0`) the game crashes at the start:

   ```
   DISABLEAVIPLAYER=1
   FSAA=0
   Windowed mode=1
   ModeWidth=1280
   ModeHeight=720
   ```

6. Start `Xenus.exe` in the copy. The first 40 seconds or so are very slow and Windows may say the game does not respond.
   Wait.

Alt+X opens the Remix menu. Remix sends crash reports to NVIDIA unless you turn that off in its welcome window or menu.

To uninstall, delete the copy.

## Build

`sh build.sh` makes `build/d3d9.dll`. It needs the 32-bit (x86) version of [w64devkit](https://github.com/skeeto/w64devkit)
in `tools/w64devkit`, or set `W64DEVKIT` to its folder. `package.ps1` then makes the zip in `release`.

## State

| Part | State |
| --- | --- |
| Main menu, intro, town by day | path traced |
| HUD, conversations, inventory, hints | drawn correctly in the screens tested |
| Sun direction | follows the game's sun, about 1 degree off in one measurement |
| Sun colour and strength | fixed values, weather and time of day are ignored |
| Frame rate | 32 to 72 fps when looking around the starting square (13 to 51 before rigid objects went out without their shader). Views with 6000 or more objects gave 3 fps before that change and have not been measured since |
| Faces | shadows show the separate polygons |
| Save pictures | black |
| Night, interiors, driving, combat, long sessions | not tested |

## Troubleshooting

`bridge.log` in the game folder shows what the DLL found. Empty files in that folder switch things on:

| File | Effect |
| --- | --- |
| `bridge.dump` | logs every draw of one frame |
| `bridge.fps` | logs the frame rate every second instead of every ten |
| `bridge.no2d` | no HUD signal, to compare |
| `bridge.noffp` | rigid objects keep the game's shader: slower, to compare when something looks wrong |

"No response" followed by a crash usually means `bridge.conf` is not in the `.trex` folder.

## License

[MIT](LICENSE). It covers the code and settings in this project, not the game or RTX Remix.
