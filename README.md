# Framewatch

Framewatch is a free, open-source Windows app that finds the videos in your Videos folder and plays each one as soon as you select it. You can browse through them and send unwanted clips to the Recycle Bin without opening and closing each video individually.

You can also:

- Rate videos from 1 to 5 stars and filter the list by rating or resolution
- Trim a video and save the part you want as an MP4 clip
- Export a full video as an MP4
- Save the current frame as a PNG screenshot
- Detect corrupted videos

![Framewatch showing the video list with resolution and rating filters next to a 4K clip playing, with the star rating, Play and Delete controls below it](image/framewatchv1.jpg)


## Tech stack

| Layer            | Tool                                      |
|------------------|-------------------------------------------|
| Language         | C++20                                     |
| Compiler         | MSVC               |
| UI framework     | Qt 6.8.3 (Widgets, Multimedia)            |
| Build system     | CMake 4.3                                 |
| Encoder          | NVENC via FFmpeg                          |

## Build from source

The simplest pipeline in ffmpeg is single-stream streamcopy, that is copying one input elementary stream’s packets without decoding, filtering, or encoding them. As an example, consider an input file called INPUT.mkv with 3 elementary streams, from which we take the second and write it to file OUTPUT.mp4. A schematic representation of such a pipeline looks like this:

![FFmpeg streamcopy diagram: a demuxer reads INPUT.mkv with three elementary streams; stream 1's packets go straight to a muxer that writes OUTPUT.mp4, and streams 0 and 2 are unused](image/steamcopy-simplest.png)


You need Visual Studio 2022 or newer with the C++ workload, Qt 6.8.3 for MSVC
(with Qt Multimedia) in `C:\Qt\6.8.3`, and vcpkg with `VCPKG_ROOT` set.

On first configure, CMake downloads the [Windows FFmpeg essentials build](https://www.gyan.dev/ffmpeg/builds/)
and checks its SHA-256 digest. The install step includes `bin\ffmpeg.exe` and
the upstream license and build notes in `licenses\ffmpeg`.

From the **x64 Native Tools Command Prompt for VS**, in the project folder:

```bat
cmake --preset msvc-release
cmake --build build/release
cmake --install build/release --prefix "%CD%\dist\Framewatch"
```

If in powershell

```bat 
cmake --install build/release --prefix "$PWD\dist\Framewatch"
```

`dist\Framewatch` is then a complete copy of the app, with Qt, FFmpeg and the
C++ runtime included. Zip that folder to make a release. The `--prefix` path
must be a full path, which is why the command uses `%CD%`.

