# vliv
The Very Large Image Viewer for Windows

Contains the source code for the main program (win32) and three sample plugins.
Plugins for more image types are available in vlivplugins repo (PNG, TIFF, JPEG, BMP, PPM, AVI, WEBP, QOI).


This program uses tiling and multiple levels (called pyramids) to allow massive images (gigapixel) images
loading on modest configurations, memory needed is generally only what needs to be displayed on a screen due to
load-on-demand schemes.
It works better on pre-computed pyramidal TIFFs.
Vliv is very small and very fast when loading images.

The three sample plugins show how to use API to implement dynamic loading (or computation) of data.

The installer for released version contains all compiled plugins.

## Portable viewer (preview)

The new Dear ImGui/GLFW viewer builds separately from the original Windows
application. It uses libvips to read image regions and recognizes pyramidal
TIFFs using either sub-IFDs or reduced top-level IFDs. It selects a pyramid
level based on zoom and keeps only visible 1024-pixel textures. Formats and
decoding behavior depend on the installed libvips loaders: in particular,
non-tiled/non-pyramidal formats may require much more memory or decoding work.
The texture budget is recalculated as half the sum of estimated available
system RAM and existing tile allocations. Smaller edge tiles are counted at their actual
size. If not all visible tiles fit, a stable pseudo-random selection is shown
and the displayed and total counts are reported. Zoom in or use a pyramidal
image to see the whole view. GPU memory is not reliably measurable across
platforms; allocation failures stop further loading for that view and are
reported. Decoder and driver memory may exceed the texture estimate.

JPEG, PNG, TIFF, BMP, PPM, WebP, QOI, JPEG 2000, EXR, PSD, and Canon CRW/CR2
are supported when the corresponding libvips loaders are installed. BMP and
PSD typically require libvips's ImageMagick loader; CRW/CR2 require its LibRaw
loader. ImageMagick's disk-backed pixel cache is disabled; its memory cache
remains enabled, so images that exceed available cache memory may fail to open.
This does not disable libvips caching or temporary files from other libraries.
JPEG XR (`.wdp`/`.hdp`) is not supported. AVI video is presented as a
contact sheet of frames, as in the original AVI plugin. Opening an AVI scans
the video to count frames, and random frame access can require decoding earlier
frames again.

Standard `.dzi` Deep Zoom XML descriptors can be opened from disk or an
HTTP(S) URL. Tiles are read from the matching `_files` directory or the
descriptor's `Url` attribute, including tile overlap. The repository's
experimental INI-style `.dzi` descriptor is not supported.

Khufu tile servers can be opened by entering their HTTP(S) base URL (or
`/info` URL) and pressing Enter, then selecting an image from the Khufu image
menu. Tiled TIFF pyramid levels are read on demand as PNG tiles. Khufu reports
only one tile size for the whole pyramid, so all levels must use that size.
The current Khufu server does not decode escaped image IDs in tile requests;
IDs must use only ASCII letters, digits, `-`, `_`, `.`, and `~`.

This is not yet a feature-complete replacement: multipage navigation, printing,
export/clipboard, general image URL loading, joystick controls, recent files,
and the old Windows plugins are not implemented in the portable viewer. The
original Windows application and its plugins remain unchanged.

### Build and run

Install CMake, a C/C++17 compiler, pkg-config, libvips (with desired image
loaders), FFmpeg development libraries, libxml2, libcurl, GLFW 3, OpenGL
development files, and Git. CMake downloads pinned Dear ImGui, Native File
Dialog Extended, and nlohmann/json sources during configuration. For example, on macOS with Homebrew:

```sh
brew install cmake pkgconf vips glfw ffmpeg
cmake -S . -B build -DCMAKE_PREFIX_PATH="$(brew --prefix)"
cmake --build build
ctest --test-dir build --output-on-failure
cd build
./vliv-portable /path/to/image.tif
```

If CMake finds libvips but compilation cannot find `vips/vips.h`, check
`pkg-config --cflags --libs vips` for missing dependencies. Homebrew's
keg-only `libarchive` may need to be added to `PKG_CONFIG_PATH`. After fixing
the path, rerun configuration with `-U __pkg_config_checked_VIPS` to refresh
a previously cached incomplete result:

```sh
export PKG_CONFIG_PATH="$(brew --prefix libarchive)/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
cmake -S . -B build -DCMAKE_PREFIX_PATH="$(brew --prefix)" \
  -DPKG_CONFIG_EXECUTABLE="$(brew --prefix)/bin/pkg-config" \
  -U __pkg_config_checked_VIPS
cmake --build build
```

If Homebrew's pkg-config metadata refers to a missing SDK, also prepend the
metadata for the selected SDK major version to `PKG_CONFIG_PATH` before
rerunning CMake:

```sh
sdk_major="$(xcrun --show-sdk-version | cut -d. -f1)"
export PKG_CONFIG_PATH="$(brew --repository)/Library/Homebrew/os/mac/pkgconfig/${sdk_major}:${PKG_CONFIG_PATH}"
```

On Linux, install the equivalent development packages (for example
`libvips-dev`, `libglfw3-dev`, `libgl1-mesa-dev`, `libavformat-dev`,
`libavcodec-dev`, `libavutil-dev`, `libswscale-dev`, `libxml2-dev`,
`libcurl4-openssl-dev`, and `libgtk-3-dev` on Debian/Ubuntu). On Windows, a MinGW/MSYS2 environment
with these libraries can be used; ensure their CMake and pkg-config paths are
visible. These platforms have not yet been validated in this repository.

Use Open to select a file, enter a path, Deep Zoom descriptor URL, or Khufu server URL and press
Enter, pass a path as the first command-line argument, or drag a file onto the
window. The file selector shows all files so formats supplied by plugins remain
selectable. Drag with the left mouse button to pan; use the
wheel to zoom around the pointer and Fit to fit the image. Tile decoding is
currently synchronous, so slow storage or decoders can temporarily block the UI.
The status bar shows original image gigapixels, selected level and level count,
level and original dimensions, and the visible viewport's integer position and
size in current-level pixels.
For multilevel images, a top-right overview uses the reduced level closest to
one quarter of the window width and marks the visible viewport in red. The
overview is built progressively from bounded image regions; its width is
limited to one quarter of the window and its height to the viewing area.

### macOS application bundle

To package the viewer and its third-party dynamic libraries, build the optional
bundle target on a native macOS filesystem:

```sh
cmake -S . -B build -DVLIV_MACOS_BUNDLE_OUTPUT_DIR="$HOME/vliv-macos"
cmake --build build --target vliv-macos-bundle
open "$HOME/vliv-macos/vliv-portable.app"
```

The bundle includes the linked libraries, installed libvips modules, and
ImageMagick coder modules when present. macOS system libraries remain dynamic.
Available formats still depend on the libvips build; external delegates and
other optional runtime resources are not necessarily bundled. Portable Vliv
plugins are still loaded separately from the current working directory.

Packaging uses ad-hoc signing and requires a filesystem that supports macOS
code signatures; some external drives cannot be used as the output directory.
The app is not notarized or signed with a Developer ID. Redistribution may
require complying with the licenses of the bundled libraries.

### Portable plugins

At startup the viewer loads shared libraries from `plugins` in its current
working directory (`.so` on Linux, `.so` or `.dylib` on macOS, `.dll` on
Windows). Plugin load errors are displayed in the viewer. The build puts the
sample debug plugin in `build/plugins`; macOS `._` metadata files are ignored.
Create an empty file ending in `.vld`
and open it to view its procedurally generated tile pyramid.

The C ABI is defined in [portable/plugin.h](portable/plugin.h), with a working
example in [portable/debug_plugin.c](portable/debug_plugin.c). Plugins export
`vliv_plugin_v1`, return image levels from largest to smallest, and supply
top-down RGBA8 regions on demand. Paths and error messages use UTF-8. Callbacks
run on the UI thread, and the library remains loaded while its images are open.
This API is separate from the Win32 plugin ABI; existing DLLs must be ported.

Vliv has been able to display interactively (zoom-unzoom pan) a 717 gigapixel image, that's 925696 x 775168 pixels. on a very modest PC.
The pyramidal tiled TIFF is 120 Gigabytes and has 11 pre-computed zoom levels.
The image has been created from Rembrand's "The Night Watch" using custom tools.

![vliv1](https://user-images.githubusercontent.com/1763447/148680797-38c5780c-fcdb-4616-9e2d-a7f16647a9f8.png)
![vliv2](https://user-images.githubusercontent.com/1763447/148680800-cb7c4339-ee4a-4870-8977-e841e285063e.png)
