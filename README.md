# Image Viewer

[![Build](https://github.com/indy256/image-viewer/actions/workflows/build.yml/badge.svg)](https://github.com/indy256/image-viewer/actions/workflows/build.yml)

Licensed under the [GNU GPL v3.0 only](LICENSE) (`GPL-3.0-only`).
Third-party dependencies retain their own licenses; see [third-party notices](THIRD_PARTY_NOTICES.md).

A single-window viewer for PNG (`.png`), JPEG (`.jpg`, `.jpeg`), JPEG 2000 (`.jp2`), WebP (`.webp`), HEIC/HEIF (`.heic`, `.heif`), and AVIF (`.avif`) images that opens in windowed mode. Launch with an image filename:

```powershell
iv photo.jpg
```

Browse PNG, JPEG, JP2, WebP, HEIC, and AVIF images in the same folder alphabetically with the Left and Right arrow keys
or the mouse wheel (up for previous, down for next).
Photos automatically fit the window, and newly added files appear without restarting.
The window title shows the file's position in the folder, such as `(10/151)`.
For files with multiple images, it also shows the selected image number,
such as `(10/151) - Image 1 - 2550 × 1622`. Thumbnails and attached videos
do not count.

Press **1** through **9** to view an image within the current file.
**1** returns to the main image. For a document scan that includes the
original camera photo, press **2** to see that photo in the same window.
Unavailable numbers do nothing. Left and Right still switch files.

Hold Ctrl and scroll up / down to zoom in / out while keeping the image point under
the pointer fixed (10%–800% of the fitted size). Drag with the right mouse button
to move the image within the viewer. Loading another image or choosing
**Reset zoom** from the right-click menu restores the centered, fitted view.

Press **R** to rotate 90° clockwise or **Shift+R** to rotate counterclockwise.
Each turn recenters the photo and resets zoom. Rotation lasts until you switch
images. **Copy** and **Save As…** include the rotation. Turning a photo leaves
the original file untouched.

Press Ctrl+C (Command+C on macOS) to copy the full-resolution image to the clipboard.
A brief "Image copied" message confirms copying from either the shortcut or menu.
The copied image excludes temporary display effects.

Use **Save As…** from the right-click menu or press **Ctrl+Shift+S**
(**Command+Shift+S** on macOS) to save a full-resolution copy as JPEG or PNG.
PNG preserves transparency. JPEG fills transparent areas with white.
Zoom, panning, sharpening and gamma do not affect saved images.

**Save As…** keeps only the displayed image. Saving a document scan leaves
out the embedded original. To save the original separately, select it with
**2** before using **Save As…**. Other images, thumbnails and attached video
are omitted. Choose a different filename to keep the source file intact.

When saving a JPEG as another JPEG, the default depends on whether you turned it.

- **Rotate without quality loss** rotates the compressed image without cropping
  or re-encoding. If a complete turn isn't possible, the viewer first tries
  to reduce the JPEG's size losslessly, then stores the turn in EXIF and
  shows “Saved with EXIF orientation”. Some apps ignore this setting. For
  those apps, save as PNG or re-encode the JPEG.
- **Optimize without quality loss** keeps the original pixels, EXIF orientation
  and color profile. It keeps the selected image's existing compression if
  optimization can't make it smaller.

Choose **Re-encode with Jpegli** to set a quality from 1 to 100 (default 90).
Re-encoding is lossy, even at 100. Settings above 90 keep full color resolution
for fine detail such as colored text. When converting another format to JPEG,
the quality control is available directly.

Press lowercase s for mild sharpening or uppercase S (Shift+S) for strong sharpening.
Press the same key again to turn it off, or the other key to switch strength.
Use Up / Down to increase / decrease gamma for
the current image in 0.1 steps (default 1.0, range 0.1–4.0). Up lightens midtones;
Down darkens them, preserving black and white. Hold an arrow key to keep adjusting. Both effects
reset when another image loads and are never saved to the image file or remembered between runs.
Press F, Enter, or double-click to switch between fullscreen and windowed mode, drag
with the left mouse button to move the window, and press Esc to exit.
In fullscreen, move the pointer to the top-right corner to reveal a close button;
click the cross to exit. It hides when the pointer leaves.
Right-click to open a menu with fullscreen, previous/next image, copy image, Save As,
rotation, reset zoom, sharpening, gamma adjustment/reset, file type registration, and exit commands.
Choose **Register file types** to add this installation to Open With for all supported
formats. On Windows it also registers Image Viewer in Default Apps for the current
user, without administrator access. On macOS, run the installed `iv.app`; on Linux,
registration creates a user desktop entry pointing to the executable or AppImage.
Choose your default viewer through the system's Open With or Default Apps controls.
Register again if you move the application.
Choose **Update to latest version** to download the matching asset from the latest
[GitHub release](https://github.com/indy256/image-viewer/releases), verify its size
and SHA-256 checksum, replace the app, and restart with the current image.
The app folder must be writable. Windows uses the system curl and PowerShell;
Linux requires curl and an AppImage installation; macOS updates the installed
`.app` from the release DMG. Downloads can be canceled before installation.
The updater replaces the app without creating a backup or rolling back. Diagnostic
logs remain in a `.iv-update-*` folder beside the app. Older releases with
mixed-case asset names are supported.
Your window size and position are remembered when switching modes.
WebP supports transparency. Animated WebP opens on its first frame.
HEIC/HEIF and AVIF open on the primary photo, with rotation and cropping applied.
Use the number keys to view other WebP frames or top-level HEIF images.
AVIF animation playback is not supported.

Building AVIF requires Perl and, on x86/x64, NASM or Yasm on PATH.

The window title includes the version detected from Git at CMake configuration time.
Release builds show their tag (for example, `Image Viewer v1.0.10`). Builds without
Git metadata show `dev`; set `-DIMAGE_VIEWER_VERSION=...` to override the version.

Build with the local Qt 6.11.2 / MinGW installation. Initial configuration downloads
pinned libjpeg-turbo, Jpegli, Highway, OpenJPEG, libwebp, Qt Image Formats, libheif,
libde265, and libaom sources. The bundled codecs need no extra runtime installation.

```powershell
$env:PATH = "C:/Qt/Tools/mingw1310_64/bin;C:/Qt/Tools/CMake_64/bin;C:/Qt/Tools/Ninja;$env:PATH"
& C:/Qt/6.11.2/mingw_64/bin/qt-cmake.bat -S . -B ../image-viewer-build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build ../image-viewer-build
& C:/Qt/6.11.2/mingw_64/bin/windeployqt.exe --release --no-translations ../image-viewer-build/iv.exe
```

Every CI build uploads standalone downloads in the workflow run's Artifacts section:

- Windows x64: `iv-windows-x64.exe`, with Qt and the compiler runtime
  linked statically. No accompanying Qt DLLs or installation are needed.
- Windows ARM64: `iv-windows-arm64.exe`, a native ARM64 executable with Qt
  and the compiler runtime linked statically.
- Linux x64: `iv-linux-x64.AppImage`. Make it executable with `chmod +x`
  and run it with an image filename. Qt is bundled inside the AppImage.
- macOS ARM64: `iv-macos-arm64.dmg` containing `iv.app`, with its Qt frameworks
  and plugins inside the bundle. Open the disk image and drag `iv.app` to
  Applications. Run `/Applications/iv.app/Contents/MacOS/iv /path/to/photo.jpg`
  or open an image with **iv** in Finder.

Linux AppImages target the Ubuntu version used by `ubuntu-latest` and newer compatible systems.
They still depend on the host's standard system libraries and graphics drivers.
macOS packages are not Developer ID signed or notarized.

On macOS, `iv.app` accepts images opened from Finder or dropped onto its Dock icon,
including when the viewer is already running. To associate a format, move `iv.app`
to Applications, select an image in Finder, press Command-I, and choose **iv**
under **Open with**, then click **Change All**. Repeat for other extensions.

Windows Release builds enable link-time optimization (LTO), optimize for size,
and strip symbols with MinGW. Set `-DIMAGE_VIEWER_LTO=OFF` to disable LTO.
Windows CI uses MSVC and builds Qt Base 6.11.2 statically with LTO and size optimization.
The Qt installation is cached per toolchain and build-script version. Linux and
macOS use prebuilt Qt. `IMAGE_VIEWER_LTO` controls the application build; Qt's
LTO setting is determined when Qt itself is built.

For an alternative MinGW build locally, use the MSYS2 UCRT64 toolchain
and put its GCC, CMake, Ninja, and Perl on PATH, then run:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-qt-windows.ps1 -WorkDirectory ../image-viewer-build/qt-ucrt-lto -InstallDirectory ../image-viewer-build/qt-ucrt-lto/install -Parallel 2
& ../image-viewer-build/qt-ucrt-lto/install/bin/qt-cmake.bat -S . -B ../image-viewer-build/iv-lto -G Ninja -DCMAKE_BUILD_TYPE=Release -DIMAGE_VIEWER_STATIC_RUNTIME=ON -DIMAGE_VIEWER_LTO=ON
cmake --build ../image-viewer-build/iv-lto --parallel 2
```

Use the same compiler for Qt and the viewer: GCC LTO archives are compiler-version dependent.
The script applies MinGW LTO workarounds to the downloaded Qt sources (bigobj and
duplicate SIMD assembler macros) and disables GCC's problematic constructor/destructor decloning pass.
Qt's Windows platform plugins, Widgets accessibility files, and widget-window implementation use native objects
to avoid a MinGW LTO COMDAT-thunk bug; Core, Gui, and the remaining Widgets code use LTO.

To reproduce the Windows CI build, open an x64 Visual Studio developer PowerShell with CMake,
Ninja, Perl, and NASM on PATH, then use separate build and installation directories:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-qt-windows.ps1 -Toolchain MSVC -WorkDirectory ../image-viewer-build/qt-msvc-lto -InstallDirectory ../image-viewer-build/qt-msvc-lto/install -Parallel 2
& ../image-viewer-build/qt-msvc-lto/install/bin/qt-cmake.bat -S . -B ../image-viewer-build/iv-msvc-lto -G Ninja -DCMAKE_BUILD_TYPE=Release -DIMAGE_VIEWER_STATIC_RUNTIME=ON -DIMAGE_VIEWER_LTO=ON
cmake --build ../image-viewer-build/iv-msvc-lto --parallel 2
```

The MSVC variant uses unmodified Qt sources with LTO and a static compiler runtime
(`/MT`). Windows CI uses MSVC; the script also retains MinGW support.

Windows ARM64 builds run on `windows-11-arm` with the ARM64 MSVC toolchain.
Each Windows architecture has its own cached Qt installation.

Pushing a version tag such as `v1.0.0` builds all four packages and publishes
a GitHub Release with the standalone downloads attached, after every build succeeds:

```sh
git tag v1.0.0
git push origin v1.0.0
```

Local builds use the selected Qt installation. With shared Qt, the following
creates a portable archive containing the required DLLs rather than a single executable:

```sh
cpack --config ../image-viewer-build/CPackConfig.cmake -C Release -G ZIP -B dist
```
