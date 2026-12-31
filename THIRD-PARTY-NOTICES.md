# Third-party software

ReelCraft's own code is licensed under the GNU General Public License, version 3 (see
[LICENSE](LICENSE)). Its source code is at https://github.com/deus-ecstasy/ReelCraft.

The ready-to-run Windows download also includes the following software, each under its own licence.

| Component | Files | Licence | Source code |
|---|---|---|---|
| FFmpeg N-129784-gdbae3e20a8, shared GPL build | `avcodec-63.dll`, `avfilter-12.dll`, `avformat-63.dll`, `avutil-61.dll`, `swresample-7.dll`, `swscale-10.dll` | GPL-3.0 ([text](LICENSE)) | https://github.com/FFmpeg/FFmpeg/commit/dbae3e20a8 · build scripts, which fetch the libraries below: https://github.com/yt-dlp/FFmpeg-Builds |
| Qt 6.10.3 (Core, Gui, Network, Svg, Widgets and plugins), dynamically linked | `Qt6*.dll` and the DLLs in the subfolders | LGPL-3.0 ([text](licenses/LGPL-3.0.txt)) | https://download.qt.io/official_releases/qt/6.10/6.10.3/single/ |
| GCC 13.1 runtime | `libgcc_s_seh-1.dll`, `libstdc++-6.dll` | GPL-3.0 with the GCC Runtime Library Exception ([text](licenses/GCC-runtime-exception.txt)) | https://gcc.gnu.org/releases.html |
| MinGW-w64 runtime and winpthreads | `libwinpthread-1.dll`, and start-up code in `ReelCraft.exe` | MIT-style and others ([winpthreads](licenses/winpthreads.txt), [runtime](licenses/MinGW-w64-runtime.txt)) | https://www.mingw-w64.org/ |

The FFmpeg build contains many other libraries, among them x264, x265, libvpx, dav1d, SVT-AV1, LAME,
Opus, Vorbis, libass, FreeType, HarfBuzz and Rubber Band. Qt contains some as well, such as FreeType,
HarfBuzz, PCRE2, zlib, libpng, libjpeg-turbo, libtiff and libwebp; their licences are listed at
https://doc.qt.io/qt-6/licenses-used-in-qt.html.

Qt and FFmpeg are separate DLLs, so you can swap in your own compatible builds. To build ReelCraft
against other versions, use `build.ps1` (see the README).
