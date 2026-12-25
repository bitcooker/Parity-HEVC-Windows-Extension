# Third-party notices

Parity HEVC Extension is licensed under the GNU General Public License, version 3 or (at your
option) any later version ([LICENSE](LICENSE)). Its binaries contain the following components,
statically linked. vcpkg builds them from source ([vcpkg.json](vcpkg.json)); the full licence
texts of the versions built are installed with the extension as `ThirdPartyNotices.txt`, which
`tools/Build-Installer.ps1` collects from vcpkg.

| Component | Version | Licence | In | Source |
|---|---|---|---|---|
| [x265](https://x265.org) | 4.3 | GPL-2.0-or-later | `ParityHevc.dll` (HEVC encoder) | https://bitbucket.org/multicoreware/x265_git |
| [FFmpeg](https://ffmpeg.org) (libavcodec, libavutil) | 9.1 | LGPL-2.1-or-later | `ParityHevc.dll` (HEVC video decoding) | https://git.ffmpeg.org/ffmpeg.git |
| [libheif](https://github.com/strukturag/libheif) | 1.23.7 | LGPL-3.0-or-later | `ParityHeif.dll`, `ParityRotate.exe` (HEIF reading) | https://github.com/strukturag/libheif |
| [libde265](https://github.com/strukturag/libde265) | 1.1.3 | LGPL-3.0-only | `ParityHeif.dll`, `ParityRotate.exe` (HEIF photo decoding) | https://github.com/strukturag/libde265 |
| [Windows Implementation Libraries](https://github.com/microsoft/wil) | 1.0.260126.7 | MIT | all binaries (headers) | https://github.com/microsoft/wil |

GoogleTest (BSD-3-Clause) is used only by the unit tests and is not part of the binaries.

Because x265 (GPL-2.0-or-later) is linked in and libde265 is LGPL-3.0-only, the binaries as a
whole are covered by GPL-3.0. FFmpeg, libheif and libde265 are LGPL-licensed; with the complete
source of this project available under the GPL, they can be replaced and relinked by building it
from source.

The setup also installs, when needed, the Microsoft Visual C++ 2015-2022 Redistributable
(Microsoft's licence terms) and Microsoft's HEIF Image Extension from the Microsoft Store
(Microsoft's licence terms, accepted through the Store).

HEVC is covered by patents; a copyright licence does not grant patent rights. See
[docs/legal.md](docs/legal.md).
