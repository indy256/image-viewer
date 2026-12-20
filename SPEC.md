# Image Viewer Specification

## Purpose

`iv` is a single-window desktop PNG, JPEG, JPEG 2000, WebP, HEIC, and AVIF viewer built with Qt Widgets. It opens a
specified image, supports fast keyboard navigation through its folder, and
updates the image list when the folder changes.

## Launch and file selection

```text
iv <path-to-image>
```

- Accept one image path, either absolute or relative to the process working
  directory. Paths containing spaces must be quoted in the shell.
- Open in windowed mode, including when displaying usage or error messages.
- Browse the supplied file's containing directory, without searching subfolders.
- Include files with `.png`, `.jpg`, `.jpeg`, `.jp2`, `.webp`, `.heic`, `.heif`, or `.avif` extensions, matched case-insensitively,
  including hidden files.
- Sort by filename in case-insensitive alphabetical order. Resolve equal
  case-insensitive names using case-sensitive order. Sorting is lexical, so
  `10.jpg` precedes `2.jpg`.
- Select the supplied file initially.
- On macOS, accept Finder Open With, file associations, and Dock file-open requests.
  Open the requested image in the existing window, switching the watched folder
  and preload cache when necessary. For multiple requests, the last image is selected.
- Display usage instructions when the application argument count is not one.
  Display an error if the supplied path is not an existing file with a supported image extension.

## Image presentation

- Show one image at a time in a single client area.
- Apply EXIF orientation during decoding. Rotate the displayed image on top
  of that orientation, keeping the cached image unchanged. Show the rotated
  dimensions in the title. Each turn restores the centered, fitted view and
  preserves sharpening and gamma. Loading another image clears the rotation.
- Center the image and scale it to fit the client area while preserving its
  aspect ratio by default. Ctrl+wheel scales the image from 10% to 800% of its
  fitted size, keeping the image point under the pointer fixed. Each wheel notch
  multiplies or divides the zoom by 1.2, with proportional changes for partial notches.
  Right-button drag moves the image within the client area. The client area clips the
  image as needed. Loading another image or choosing **Reset zoom** restores the
  centered, fitted view. Zoom and dragging work with sharpening and gamma.
- Use smooth scaling and a dark gray background (`#1c1c1c`) in unused areas.
- Refit the displayed image when the window size changes.
- Show loading, usage, waiting, and decoding-error messages as centered white
  text within the same window.

## Controls

| Input | Behavior |
| --- | --- |
| Left arrow | Select the preceding image in the sorted list. |
| Right arrow | Select the following image in the sorted list. |
| 1 through 9, including the numeric keypad | Select an image within the current file in the same window. 1 selects the main image. Ignore unavailable numbers, modified shortcuts and auto-repeat. |
| R / Shift+R | Rotate 90° clockwise / counterclockwise. Ignore auto-repeat and do nothing when no image is loaded. Leave the source file unchanged. |
| Ctrl+C / Command+C on macOS | Copy the full-resolution image to the clipboard, including decoded orientation, rotation and transparency, without temporary sharpening or gamma. Do nothing when no image is loaded. Holding the shortcut does not repeatedly copy. |
| Ctrl+Shift+S / Command+Shift+S on macOS | Open Save As for the current image. Ignore auto-repeat. |
| Mouse wheel up / down | Select the preceding / following image, one file per wheel notch. |
| Ctrl + mouse wheel up / down | Zoom the current image in / out around the pointer without switching files. Do nothing when no image is loaded. |
| Right-button press and drag | Move the image within the client area in either window mode. Do nothing when no image is loaded. |
| F / Enter (including numeric keypad Enter) | Toggle fullscreen and windowed mode. Holding the key does not repeatedly toggle. |
| s / S (Shift+S) | Toggle temporary mild / strong display sharpening for the current image. Strong mode doubles the mild detail boost. Pressing the same key again turns sharpening off; the other key switches strength. Holding either key does not repeatedly toggle. Resets when another image loads; never modifies image files or persists between runs. |
| Up / Down arrow | Increase / decrease temporary gamma in 0.1 steps, bounded to 0.1–4.0 (default 1.0). Uses output = input^(1/gamma): Up lightens midtones, Down darkens them, preserving black, white, and transparency. Holding a key repeats the adjustment. Works with sharpening and resets when another image loads; never modifies image files or persists between runs. |
| Left-button double-click in the client area | Toggle fullscreen and windowed mode. |
| Esc | Close the viewer. |
| Right-click | Open a context menu in either window mode with fullscreen, previous/next image, copy image, Save As, clockwise and counterclockwise rotation, reset zoom, sharpening (Off/Mild/Strong), gamma (increase/decrease/reset), and exit. Show current fullscreen and sharpening selections and gamma value. Disable unavailable commands. Esc dismisses the menu without closing the viewer. |
| Pointer over the top-right corner in fullscreen | Reveal a 48 by 48 logical-pixel button with a cross. Click it to close the viewer. It hides when the pointer leaves or fullscreen ends. |
| Left-button press and drag in windowed mode | Move the window through the platform's system-move operation. |

Navigation stops at the first and last files without wrapping. Touchpad or touch
gestures work when the operating system delivers the corresponding mouse events.
Window and image dragging begin after the platform drag-distance threshold is reached.

The number keys select the first nine images in a file. Switching images
resets the view and temporary effects. Re-selecting the displayed image
leaves its view unchanged. Opening or navigating to a file selects its
main image. Unrelated folder changes preserve the current image.

Copying an image with the shortcut or context menu shows an "Image copied" notice
near the bottom center for two seconds. Copying again restarts the timer. The
notice does not take focus or intercept mouse input, and appears in both window
modes. No notice is shown when no image is loaded.

## Saving images

**Save As** starts in the source folder and suggests the original base name
with `-copy` appended. Suggest JPEG for JPEG sources and PNG otherwise.
Accept `.jpg`, `.jpeg` and `.png` case-insensitively. Use the selected filter
for an omitted extension. Confirm any overwrite of the final path. Canceling
either dialog leaves existing files untouched.

- Save the image and rotation selected when the command was invoked, at full
  resolution. Exclude pan, zoom, temporary gamma and sharpening.
- Save only the displayed image, initially the main image. For lossless JPEG
  saves, isolate the selected JPEG stream and remove appended data
  (including original photos, additional frames and video), MPF indexes,
  associated camera XMP and JPEG previews before optimizing, rotating or
  copying. Remove JFIF thumbnails while retaining the density information.
  Respect marker lengths across scans so embedded end markers do not truncate
  the image. If the selected image has no identifiable end, leave the destination
  untouched. Explain the omission of extra images and video in the JPEG dialog.
- PNG preserves transparency. New JPEGs use Jpegli with a user-selectable
  quality of 1–100, initially 90. Use 4:2:0 chroma subsampling up to quality
  90 and full 4:4:4 chroma above it. Composite transparency onto white. Apply
  decoded orientation once and retain the RGB color profile when available.
- When saving a rotated JPEG as JPEG, default to **Rotate without quality loss**.
  Treat a zero in a well-formed orientation field as normal (1) and reuse
  that field when saving a turn.
  Combine the requested turn with the primary EXIF orientation, including
  any reflection. Use a perfect libjpeg-turbo coefficient transform, keep
  the smaller sequential or progressive result, and reset the copied
  orientation to normal. Never crop, leave an edge unturned or silently
  re-encode. If the transform would affect partial blocks or the turn
  cancels the original orientation, run the same lossless optimization as
  for an unrotated JPEG before applying the requested EXIF orientation.
  When optimization fails or would be unsafe, change only the EXIF orientation.
  Warn in the dialog that some apps ignore EXIF and confirm this path with
  a “Saved with EXIF orientation” notice. If orientation cannot be updated
  safely, report an error and leave the destination untouched.
- For unrotated JPEG-to-JPEG saves, default to **Optimize without quality loss**. Use
  libjpeg-turbo to generate sequential and progressive JPEGs from the original
  coefficients, retaining the EXIF orientation and ICC profile. Keep the
  smallest of the isolated selected image and both optimized files, preferring the
  original compression on ties. Skip optimization for private JFIF or Adobe
  marker extensions and recoverable JPEG warnings.
- For either lossless option, report an error if the source file's recorded
  size or modification time has changed. **Re-encode with Jpegli** enables
  the quality controls and applies rotation to the decoded pixels.
- Disable Save As when no image is loaded or a save is in progress. Encode in
  a worker and commit the output atomically. Check the destination size and
  modification time again before replacing it. Report errors in a dialog and
  confirm success with a two-second "Image saved" notice. Keep the current
  selection and let the folder watcher discover the new file.

## Window behavior

### File type registration

The context menu includes **Register file types**, available even without an image.
Register PNG, JPG/JPEG, JP2, WebP, HEIC/HEIF and AVIF as supported formats for this
installation. Report success or a registration error in a dialog.

- Windows: write per-user ProgID, OpenWithProgids and application capabilities,
  and notify the shell. Quote the executable and file argument in the open command.
- macOS: register the running `.app` bundle with Launch Services.
- Linux: install a user desktop entry and icon, pointing to the persistent AppImage
  path when applicable; refresh the desktop database if the utility is available.

Registration is repeatable and updates the installation path. Existing default
applications remain selected; the success dialog explains how to choose defaults.

### Updating the application

The context menu includes **Update to latest version**, available without an image.
Read the latest stable release from the GitHub API for `indy256/image-viewer` and
select the asset for the running application's OS and architecture, matching names
case-insensitively for compatibility with older releases. Windows supports x64 and
ARM64, Linux supports x64 AppImages, and macOS supports ARM64 `.app` installations.

Download over HTTPS, require the release's SHA-256 digest and exact asset size,
and stage the update beside the current app. A modal progress dialog permits
cancellation until handoff. Report missing assets, network errors, invalid
checksums, missing system tools, and unwritable install locations without replacing
the running application. Windows and Linux report when the current file already
matches the latest release. No GitHub authentication is required for public releases.

After the helper signals readiness and the viewer commits the handoff, quit the
viewer, wait for its process to exit, replace the executable
(or entire macOS bundle), and restart with the selected image's absolute path.
Use a detached hidden PowerShell helper on Windows and a shell helper on Unix.
Keep diagnostic logs in the staging directory. Do not create a backup or roll back
after replacement. Report installation or relaunch failures; Windows also detects immediate exit.
Do not request elevation. macOS stages the app using hdiutil and ditto; Linux
restarts the persistent AppImage with its old mount environment removed.

### Fullscreen and windowed mode

Fullscreen fills the screen without a title bar or frame. On Windows, fullscreen
also suppresses the compositor border and rounded corners so the viewer covers
the screen edges and corners.

Windowed mode has the platform title bar and resizable frame. On Windows, the
title bar immediately reflects the actual activation state when restored.
On Linux, the window manager controls fullscreen decorations. Returning to
windowed mode requests foreground stacking and keyboard focus on the next event
loop turn, without changing the native decoration flags.

The initial window is centered on the available desktop.
Once an image is decoded, its dimensions determine the initial client size,
reduced proportionally when necessary so the outer window occupies at most 85%
of the available screen width and height. If the image is still loading, this
sizing is deferred until an image becomes available.

Later fullscreen transitions preserve the windowed size, position, and maximized
state within the current application session. Repeated transitions retain the
same restored size. Navigating to another image does not automatically resize an
already fitted window. Window state is not persisted between application runs.

For a selected file, the title has this format:

```text
CurrentDir/filename (position/total) - width × height - Image Viewer version
```

`CurrentDir` is the containing folder's final name, not its full absolute path.
`position` is one-based. The title updates with the selection and file count.
For files with multiple images, insert `Image N` between the file position
and resolution. The main image shows `(10/151) - Image 1 - 2550 × 1622` and
the second shows `(10/151) - Image 2 - 2304 × 4096`. Omit the image number
for single images, while loading a file and on decoding errors.
Count complete top-level JPEGs, primary and other top-level HEIF images, and
frames reported by the image reader. Exclude thumbnails and attached videos.
Cache the count with the decoded image and keep the selection through rotation.
In fullscreen, briefly show the selected image number and total on a switch.
Resolution is the decoded image's width and height in pixels, after orientation,
and appears once decoding finishes. It is omitted while loading or on a decoding error.
Usage, invalid-startup-path, and empty-folder views use `Image Viewer version` as the title.

## Preloading and responsiveness

- Cache decoded images at full resolution for the current file and up to 5
  preceding and 5 following files: a sliding range of up to 11 files.
- Decode PNG, JPEG, JP2, WebP, HEIC, and AVIF images in background workers with at most seven requests
  in flight. Each JP2 request uses an independent OpenJPEG decoder.
- Prioritize the current selection, then its nearest neighbors.
- Display cached images without waiting for disk access or decoding. Display a
  loading message when the selected file is not yet cached.
- Decode additional images on demand. Cache the main image and the most
  recently viewed extra image for the current file. Keep the previous image
  visible during decoding. Only the latest selection can replace it. If the
  requested image cannot be decoded, show a notice and keep the previous image.
- Evict cached entries outside the current range and invalidate changed files.
- Accept background results only when the file still belongs to the current
  cache range and its recorded size and modification time still match.
- Retain decoding failures as cache entries so unreadable files can display an
  error while navigation remains available.

Memory consumption depends on image dimensions; the cache has a file-count
limit rather than a fixed memory budget. Image decoding uses a 1024 MiB allocation
limit. JP2 decoding checks estimated raster and component-buffer sizes before
decoding; OpenJPEG's internal working memory is additional. This is separate from
the cache, and `QT_IMAGEIO_MAXALLOC` overrides the limit in MiB.
Navigation to uncached images depends
on storage and decoding speed. Closing the viewer waits for outstanding workers
to finish safely.

## Live folder updates

Use filesystem event notifications for the containing folder and individual
PNG, JPEG, JP2, WebP, HEIC/HEIF, or AVIF files. Group events with a 150 ms debounce before rescanning; there is no
periodic polling.

Rescans discover added, removed, renamed, and changed files, rebuild alphabetical
order, and update file watches. Individual file notifications cover writes to
existing files, while directory notifications support additions and replacements.
Change detection uses file size and last-modified time.

Preserve the selected path when it remains present. If it disappears, select the
file at its previous list index, clamped to the new list bounds. When the folder
has no PNG, JPEG, JP2, WebP, HEIC/HEIF, or AVIF files, display a waiting message and continue watching it. Select the
first available image when files appear in the empty folder.

## Build and distribution

The project uses C++17, CMake 3.21 or newer, and Qt 6.8 or newer with Widgets.
The executable target is `iv`. Windows builds also link the system DWM library.
JPEG 2000 support uses a static Qt image plugin backed by OpenJPEG 2.5.4.
PNG uses Qt's built-in image reader, including transparency, without an additional
image plugin. Transparent pixels show the viewer's background.
JPEG loading uses a statically linked libjpeg-turbo 3.1.3 decoder with required
SIMD acceleration. Each worker owns its decoder; RGB and grayscale images decode
through privately prefixed libjpeg symbols so static Qt and the accelerated
decoder cannot mix their internal implementations. Images decode
directly to display pixels, preserving ICC profiles and EXIF orientation. CMYK and
higher-precision JPEGs use Qt's reader. The configured image allocation limit also
bounds the accelerated output raster and, separately, decoder working buffers.
Recoverable JPEG warnings, such as extraneous bytes before a marker, do not
prevent displaying the decoded image. Fatal decoder errors still fail loading.
JPEG encoding links Jpegli and Highway statically. Use Jpegli's prefixed
encoder API with the existing libjpeg-turbo headers. Qt supplies PNG encoding.
Configure with `-DIMAGE_VIEWER_BUILD_TESTS=ON` and run `ctest --test-dir build
--output-on-failure` to check JPEG decoding, PNG and JPEG export, lossless
optimization, orientation, transparency and save errors.
Initial configuration downloads the checksum-verified OpenJPEG source archive;
subsequent builds reuse it. A C compiler is required to build the codec.

With a suitable Qt installation configured:

```sh
qt-cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

Windows Release and MinSizeRel builds enable link-time optimization by default,
subject to a compiler-support check. `-DIMAGE_VIEWER_LTO=OFF` disables it. MinGW
builds optimize for size and strip symbols; MSVC builds use size optimization and
linker elimination of unused or identical code. Windows CI uses MSVC to build Qt Base 6.11.2
from checksum-verified sources with static linking, LTO, size optimization, and
bundled dependencies. Its installation is cached by toolchain and build-script
version. Linux and macOS retain prebuilt Qt.
With MinGW, the Windows platform plugins, Widgets accessibility sources, and widget-window implementation are excluded
from LTO to avoid MinGW duplicate-thunk errors while preserving accessibility.
The Qt build script also supports MSVC through `-Toolchain MSVC`, using separate
sources and build directories, unmodified Qt sources, LTO, and the static runtime.
`IMAGE_VIEWER_STATIC_RUNTIME=ON` selects `/MT` for the MSVC viewer and bundled codecs.

Local runtime deployment follows the selected Qt installation: shared Qt requires
its runtime libraries to accompany the executable. The Windows CI build uses
static Qt and compiler-runtime linking for the standalone executable.

| Distribution platform | Deliverable |
| --- | --- |
| Windows x64 | `iv-windows-x64.exe`, with Qt and compiler runtime linked statically; Windows system libraries remain external. |
| Windows ARM64 | `iv-windows-arm64.exe`, a native ARM64 executable with Qt and compiler runtime linked statically; Windows system libraries remain external. |
| Linux x64 | `iv-linux-x64.AppImage`, bundling Qt; requires executable permission and compatible host system libraries and graphics drivers. |
| macOS ARM64 | `iv-macos-arm64.dmg`, containing `iv.app` with its Qt frameworks and plugins. |

Linux packages target the Ubuntu version used by the build runner and compatible
newer systems. The macOS application is not Developer ID signed or notarized.
The Linux AppImage bundles the XCB/X11 client libraries, including XCB cursor and
XKB keyboard support, plus `libOpenGL.so.0` and `libGLdispatch.so.0`; its launcher
adds the bundled library directory to `LD_LIBRARY_PATH`. GPU drivers remain external.
The host supplies glibc and its ELF loader; these and glibc companion libraries
are excluded from deployment to avoid mixing incompatible runtime versions.

GitHub Actions builds Release packages on `ubuntu-latest`, `windows-latest`, `windows-11-arm`, and
`macos-latest` for pushes, pull requests, and manual workflow runs. Each build
uploads its platform artifact. Windows CI checks executable architecture and runtime DLL dependencies.
The Windows ARM64 job uses native ARM64 MSVC tools and a separate Qt cache.

An independent Windows x64 fast-build job uses cached prebuilt Qt 6.8.3 for
MSVC, disables LTO and static-runtime linking, and uploads `windows-x64-fast`.
This portable artifact includes `bin/iv.exe`, Qt DLLs, plugins, runtime files,
and license notices. It is available from workflow runs and is excluded from
release assets; release publication does not wait for this job.

Pushing a version tag matching `v*` publishes the four deliverables to a GitHub
Release after all platform builds succeed. An existing release for the tag is
updated with the generated binaries.

WebP support uses Qt Image Formats 6.8.3's static WebP plugin with libwebp 1.6.0.
Configuration downloads checksum-verified source archives. Lossy, lossless, and
transparent WebP images are supported. Animated WebP opens on the first frame.
Composite intervening frames in order when selecting a later frame.

HEIC and HEVC-encoded HEIF support uses a static Qt image plugin backed by
libheif 1.23.4 and libde265 1.1.2, built from checksum-verified source archives.
No system HEIC codec is required. Display the primary image first, followed
by the remaining top-level images in container order. Exclude thumbnails,
grid tiles and auxiliary images. Container rotation,
mirroring, cropping, and transparency are applied. High-bit-depth images are
converted to 8-bit RGBA for display. Each background request uses its own decoder.

AVIF support shares the HEIF reader and uses bundled libaom 3.13.3 for AV1
decoding. The primary still image is displayed by default, including transparency and
container transformations. Animation playback is not supported. Building requires
Perl and an assembler (NASM or Yasm) on x86/x64.
