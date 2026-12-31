# ReelCraft

Video editing software for Windows, written in C++20.

**To use it:** download the Windows zip from the
[latest release](https://github.com/deus-ecstasy/ReelCraft/releases/latest), unzip it anywhere and run
`ReelCraft.exe`. It needs 64-bit Windows 10 or 11, and nothing has to be installed. To make the app
from the source code instead, see [Building](#building).

## Making a video

1. **Import** clips, pictures and music (the button, `Ctrl+I`, or drop files on the window).
2. **Drag** them to the timeline, or press **+** on a clip. The first clip can set the project's size
   and frame rate.
3. **Cut**: drag clip edges to trim, `Ctrl+B` splits at the playhead, `Del` deletes, `Shift+Del`
   deletes and closes the gap.
4. **Decorate**: drop transitions between clips, effects and filters on clips, titles and shapes on
   the track above. The panel on the right edits whatever is selected.
5. **Export** (`Ctrl+E`).

`F1` lists every keyboard shortcut.

## What it does

| Area | Features |
|---|---|
| Timeline | Any number of video and audio tracks, snapping, ripple mode, split, trim, copy/paste, markers, freeze frame, detach audio, hide/mute/lock tracks, 200 undo steps |
| Picture | Move, scale and rotate by hand on the preview, crop, flip, fit modes, blurred background, blend modes, masks, green screen |
| Colour | 12 controls (exposure, contrast, highlights, temperature...) and one-click filters |
| Effects | Blur, light, distortion, stylised and film effects, with adjustable settings, stackable |
| Transitions | Dissolves, wipes, moves and stylised transitions |
| Titles | Ready-made titles, lower thirds, subtitles and credits, in/out animations, any installed font |
| Elements | 16 shapes, colour backgrounds |
| Motion | Keyframes for position, scale, rotation, opacity and volume |
| Sound | Volume, fades, balance, pitch, bass, treble, noise reduction, crossfades, built-in sound effects, voice-over recording |
| Speed | 0.05x to 100x with the pitch kept, reverse |
| Subtitles | Import and export `.srt` |
| Export | MP4 (H.264, H.265), MOV (ProRes), WebM (VP9), GIF, MP3, WAV. Uses the graphics card when it can |
| Safety | Autosave every 20 seconds and restore after a crash, search for moved files |

## Not included

There are no AI tools, no online stock library, no screen recorder, no speed ramps (a clip has one
speed), and no LUT import. Video is decoded on the processor, not the graphics card.

## Building

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1          # compile and refresh .\app
powershell -ExecutionPolicy Bypass -File build.ps1 -Tests   # compile and run all tests
```

Needs Qt 6 (MinGW), GCC, CMake, Ninja and a shared FFmpeg SDK. The script takes them from the
`MusicHubBuild` toolchain folder in `%LOCALAPPDATA%`; pass `-Toolchain` and `-FFmpeg` to use others.

| Folder | Contents |
|---|---|
| `src/core` | The project itself: clips, tracks, every editing operation, undo, files. No drawing |
| `src/engine` | Decoding, the OpenGL compositor, sound mixing, playback, export, effects catalogue |
| `src/ui` | Windows, panels, timeline |
| `tests` | Automatic tests, plus `bench` for measuring speed (`bench.exe <video file>`) |

- A new effect, filter or transition is one entry in `src/engine/Catalog.cpp`: a name, its settings and a few lines of GLSL.
- Preview, export and library thumbnails all use the same compositor, so an export looks like the preview.
- The test footage has its frame number drawn into the picture and a beep every second. That is how the
  tests check that exports have every frame in place and the sound in sync.

## Licence

ReelCraft is free software under the [GNU General Public License, version 3](LICENSE). You may use,
change and share it; if you distribute the app or a changed version, you must offer its source code
under the same licence.

It uses [FFmpeg](https://ffmpeg.org) (a GPL build, which includes x264 and x265) and
[Qt 6](https://www.qt.io) (under the LGPL). [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md) lists
everything in the ready-to-run download and where its source code is.
