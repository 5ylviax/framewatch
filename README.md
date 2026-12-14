# Framewatch

Review and clean up your game clips quickly and efficiently. Framewatch automatically finds video clips in your Videos folder, allowing you to browse through them using the arrow keys and delete unwanted clips without having to open and close each video individually.

Framewatch also detects corrupted video files and stores their information in the application's Roaming AppData directory. This allows the application to remember previously detected corrupted files between sessions, so you don't have to identify them again every time you launch Framewatch.

![Framewatch showing the clip list with resolution filters next to a 4K Apex Legends clip playing](image/FrameWatch-desktop-application.png)

## Browse your library

**Videos** lists recordings in the Windows Videos folder. **Saved Clips**
keeps Framewatch MP4 exports separate, including full-length exports. Select
one to play or trim it again. **Screenshots** lists saved frames newest first.
Select a frame to preview it or use **Open Folder** to find it in Explorer.

Click a star under **My rating** to give a video or saved clip 1 to 5 stars.
Use **Clear rating** to remove it. The rating filter shows an exact star
count, **Unrated**, or **All ratings** and works with the resolution filter.
Ratings are local to your Windows account. Moving, renaming, or modifying
a file can reset its rating.

Framewatch recognizes exports by their generated filenames. It checks the
default and currently configured output folders. Renamed files may no longer
appear in these tabs.

## Save locations

Open **Settings** and use **Browse** to choose each destination. **Videos**
is for full-length exports and repaired copies, **Clips** for trimmed sections,
and **Screenshots** for PNG frames. **Reset** restores a row's default.
Click **Save** to keep changes across launches. Existing files stay in place.
The startup library scan still covers the Windows Videos folder.

## Repair a clip

Select a recording and choose **Check Recovery** to try decoding one frame.
A readable frame suggests some footage may be recoverable. It doesn't guarantee
the whole video can be restored. **Repair Clip** appears only for recordings
flagged as damaged that contain data. Framewatch works locally
and keeps the original untouched. By default a successful repair saves a separate file
beside it, such as `match_repaired.mp4` or `match_repaired_2.mp4`. Choose
**Play Copy** to review it.

Framewatch first tries to rebuild the container without re-encoding. If that
fails or the copy has decoding errors, it tries to recover readable frames
as H.264 video in an MP4 using NVIDIA NVENC, with a CPU fallback. FFmpeg
checks the recovered video and audio before Framewatch saves the copy.
Damaged sections can be missing. Empty files and recordings with a missing
MP4 index may have no recoverable footage. Cancelling discards the temporary files.

## Save a section or frame

Drag the left and right handles below the playback timeline to preview the
start and end. The highlighted section starts as the whole recording.
Use the arrow keys for 100 ms adjustments and Space to switch handles.
With the whole timeline selected, **Save Video** exports the full recording.
After trimming, click **Save Clip** to export the highlighted section as an
MP4. Both default to `Videos\Framewatch\Clips` and appear in the list.

Pause on a frame and click **Save Frame** to save a PNG without player
controls under `Videos\Framewatch\Screenshots`.

Under **Settings > Clip Export**, **Auto** tries NVIDIA H.264 first and
retries on CPU if encoding fails. Choose **NVIDIA NVENC H.264**,
**NVIDIA NVENC H.265 / HEVC**, or **Software x264**
to force one encoder. The progress and completion dialogs show which encoder
ran. Decoding, filtering, and audio can still use CPU time with NVENC.
Full verification adds a second pass and is off by default for exports.
Repairs always run verification. Preferences persist across launches.

Choose **Speed and quality** for full videos and trimmed clips. Balanced
keeps the previous settings. Fastest trades detail for encoding speed.
Best quality uses more time to preserve detail and can produce larger files.
All three keep the source resolution and frame timing.

| Setting | NVIDIA H.264 and HEVC | CPU x264 |
| --- | --- | --- |
| Fastest | P1, CQ 28 | ultrafast, CRF 28 |
| Balanced | P2, CQ 20 | veryfast, CRF 20 |
| Best quality | P7, CQ 16 | slow, CRF 16 |

Enable **Set video bitrate** to set a target and maximum in Mbps. In this
mode the preset controls encoding effort while variable bitrate replaces
CQ or CRF. The maximum applies to buffered video and excludes audio.
AAC bitrate is in kbps per track. The size estimate uses the selected duration
and target rates, so actual size can vary.

**Settings > Export History** compares the last 100 successful exports
on this computer. Bold values differ from the newest column. For a fair
comparison, use the same source and range. Average data rate includes
audio and MP4 overhead. Export time includes any verification or retry.
**Clear History** removes these local records, including stored paths,
and leaves the files in place.

A short boing signals a successful export. The completion dialog and the
details under **Saved Clips** show elapsed time, including retries and optional
verification. New MP4 exports store this time in the Comment field. Older
exports can show the time if their path still matches an export history entry.

## Tech stack

| Layer            | Tool                                      |
|------------------|-------------------------------------------|
| Language         | C++20                                     |
| Compiler         | MSVC               |
| UI framework     | Qt 6.8.3 (Widgets, Multimedia)            |
| Build system     | CMake 4.3                                 |
| Package manager  | vcpkg                                     |
| Capture API      | Windows.Graphics.Capture                  |
| Encoder          | NVENC via FFmpeg                          |
| Computer vision  | OpenCV + Tesseract                        |

## Build from source

The simplest pipeline in ffmpeg is single-stream streamcopy, that is copying one input elementary stream’s packets without decoding, filtering, or encoding them. As an example, consider an input file called INPUT.mkv with 3 elementary streams, from which we take the second and write it to file OUTPUT.mp4. A schematic representation of such a pipeline looks like this:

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

cmake --install build/release --prefix "%CD%\dist\Framewatch"

`dist\Framewatch` is then a complete copy of the app, with Qt, FFmpeg and the
C++ runtime included. Zip that folder to make a release. The `--prefix` path
must be a full path, which is why the command uses `%CD%`.

