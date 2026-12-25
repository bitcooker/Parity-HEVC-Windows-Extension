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
source). The repository is private today, so sharing a setup means also sharing the
source with that person, for example by giving them access to the repository or a source
archive of the tag.

## Patents

HEVC is covered by patents, for encoding as for decoding; **a copyright licence such as the
GPL grants no patent rights**. Most European countries, including Germany and Austria,
exempt acts done privately and for non-commercial purposes from patent rights. The
project is used on that basis and is not published: the repository is private, and its
releases are visible only to people with access to it.

Encoding through a GPU's encoder would use the driver vendor's licensed implementation;
the extension's x265 encoder and its software decoders (libde265, FFmpeg) are
implementations without a patent licence.

## Windows

Registering a third-party WIC codec and Media Foundation transforms are supported Windows
features. The project does not use or modify Microsoft's HEVC extension packages; the
setup installs Microsoft's HEIF Image Extension from the Microsoft Store under Microsoft's
terms, and the Visual C++ Redistributable under its licence.

## Before publishing more widely

- HEVC patent licensing (see `docs/legal.md` in the Parity repository). Decoding only on
  the GPU reduces the exposure but does not settle it.
- A public source offer: a public repository, or source archives with each release.
- Code signing.
