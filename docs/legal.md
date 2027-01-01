# Licences and patents

> Not legal advice. This summarises the author's understanding.

## This project's licence

Copyright (C) 2026 bitcooker. Parity HEVC Extension is free software, licensed under the
**GNU General Public License, version 3 or (at your option) any later version**
([LICENSE](../LICENSE)). The licence follows from what the binaries are linked with:

- `ParityHevc.dll` statically links **x265** (GPL-2.0-or-later) and **FFmpeg**'s HEVC
  decoding libraries (LGPL-2.1-or-later, built without its GPL parts), so it is
  distributed under the GPL.
- `ParityHeif.dll` and `ParityRotate.exe` statically link **libheif** (LGPL-3.0-or-later)
  and **libde265** (LGPL-3.0-only), which GPL-2.0-only could not be combined with. Static
  linking of LGPL code is allowed when users can rebuild with their own version of the
  library, which the complete source under the GPL provides.
- **WIL** (MIT) is compatible with the GPL.

The full texts are installed with the extension (`License.txt`, `ThirdPartyNotices.txt`
in its program folder), and the setup shows the licence before installing. Component
versions and sources: [THIRD-PARTY-NOTICES.md](../THIRD-PARTY-NOTICES.md).

**Passing the setup on** (to anyone, in any form) requires, under the GPL, that the
recipient can get the complete corresponding source: this repository at the release's
commit, plus the dependency versions pinned by `vcpkg.json` (vcpkg downloads their
source).

## Patents

HEVC (H.265) is covered by patents, for decoding and encoding. **Copyright licences such as
the GPL and LGPL grant no rights under other companies' patents**, and x265 says the same
about [its own licence](https://x265.readthedocs.io/en/release_4.1/introduction.html). The
patents are licensed mainly through two pools, Access Advance (HEVC Advance) and VCL
Advance (formerly MPEG LA's); some holders belong to neither. This project holds no patent
licence.

- Pool royalties are aimed at makers of devices and commercial products.
- HEVC Advance [announced in 2016](https://www.prnewswire.com/news-releases/hevc-advance-announces-royalty-free-hevc-software-300367212.html)
  that it seeks no licence or royalties for HEVC in application software downloaded to a PC
  or mobile device after its sale, decoding or encoding in software on the CPU, subject to
  conditions. The policy covers only that pool.
- In several European countries, including Germany and Austria, private non-commercial use
  is exempt from patent rights. Distributing copies to others is not private use.

So free, non-commercial distribution without a licence is common (below), with a small
legal risk that depends on the country. Selling the extension, or shipping it on devices,
would call for patent licences first.

## How other software handles HEVC

| Software | HEVC support | Approach to patents |
|---|---|---|
| [VLC](https://www.videolan.org/legal.html) | Decodes in software and on the GPU; x265 in its GPL builds | VideoLAN, in France, holds that software patents are not valid under French and European law |
| [FFmpeg](https://ffmpeg.org/legal.html) | Decoder; x265 optional | Publishes [source code only](https://ffmpeg.org/download.html); warns that commercial products may owe royalties |
| [HandBrake](https://handbrake.fr/docs/en/latest/technical/video-codecs.html) | Ships x265, and uses GPU encoders | Distributed free as open source |
| [GIMP](https://developer.gimp.org/core/standards/images/) | HEIC through libheif; the Windows build includes libde265 and x265 | Its plug-in checks at run time for HEVC, as many distributors do not package it |
| [ImageMagick](https://github.com/ImageMagick/ImageMagick/discussions/8490) (Windows) | Reads HEIC, does not write it | Writing left out for licensing reasons |
| [OBS Studio](https://obsproject.com/kb/hardware-encoding) | Encodes HEVC with the GPU's encoder; its software encoder is H.264 | Leaves HEVC encoding to licensed hardware |
| [Fedora](https://docs.fedoraproject.org/en-US/quick-docs/installing-plugins-for-playing-movies-and-music/) | Not in its official packages | Leaves HEVC to the third-party RPM Fusion repositories |

This project is closest to VLC and GIMP: free, open source, with software HEVC codecs, and
GPU decoding where available.

## Windows

Registering a third-party WIC codec and Media Foundation transforms are supported Windows
features. The project does not use or modify Microsoft's HEVC extension packages; the
setup installs Microsoft's HEIF Image Extension from the Microsoft Store under Microsoft's
terms, and the Visual C++ Redistributable under its licence.

## Publishing builds

- The source must be available with them: a public repository, or source archives with
  each release.
- Without code signing, Windows SmartScreen warns before running the setup.
