# RTX Remix for Boiling Point (experimental)

`d3d9.dll` that lets [NVIDIA RTX Remix](https://github.com/NVIDIAGameWorks/rtx-remix) path trace the game. Remix needs
the camera and object positions in a form this game never sends. This DLL reads them from the game's shader constants
and passes them on, together with the sun and a signal for where the HUD starts. Details are at the top of `d3d9.c`.

This is a prototype, tested on one PC with Remix 1.6.1 and the Unofficial Patch, at 1280x720. Expect defects.

The Xbox controller mod for the same game is a separate project and not needed here.

## Install

Use a copy of the game folder, not your normal installation. The Remix files and the game are not in this repository.

1. Unpack the Remix 1.6.1 release into the copy, in the folder with `Xenus.exe`.
2. Rename Remix's `d3d9.dll` to `d3d9_remix.dll`.
3. Build this DLL with `sh build.sh` and copy `build/d3d9.dll` next to it. The build needs the 32-bit (x86) version of
   [w64devkit](https://github.com/skeeto/w64devkit) in `tools/w64devkit`, or set `W64DEVKIT` to its folder.
4. Copy `rtx.conf` to the same folder and `bridge.conf` to `.trex`, replacing the one there.
5. Start `Xenus.exe`. The first 40 seconds or so are very slow and Windows may say the game does not respond. Wait.

Alt+X opens the Remix menu. Sending crash reports to NVIDIA is on by default, you can turn it off there.

To uninstall, delete the copy.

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

"No response" followed by a crash usually means the `bridge.conf` from this folder is not in `.trex`.
