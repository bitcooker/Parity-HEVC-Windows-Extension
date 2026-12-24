# Licences and patents

> Not legal advice. This summarises the author's understanding for personal use.

## Personal use

This extension is built and used only on the author's own computer, for private,
non-commercial purposes.

- **Copyright.** libheif and libde265 (LGPL-3.0), WIL (MIT) and GoogleTest
  (BSD-3-Clause) allow private use and modification without conditions. Their
  obligations (licence texts, source code, replaceable LGPL libraries) apply only when
  the software is given to others. The same holds for the software HEVC encoder of phase
  10, x265 (GPL-2.0), which is linked into `ParityHevc.dll`: that DLL must not be passed
  on without its source code under the GPL.
- **Patents.** HEVC is covered by patents, for encoding as for decoding. Most European
  countries, including Germany and Austria, exempt acts done privately and for
  non-commercial purposes from patent rights. This is also why the project is not
  distributed. Encoding with the GPU's encoder (phase 10) uses the driver vendor's
  licensed implementation.
- **Windows.** Registering a third-party WIC codec is a supported Windows feature. The
  project does not use or modify Microsoft's HEVC extension packages.

## If the project were ever distributed

All of the following would need to be resolved first:

- HEVC patent licensing (see `docs/legal.md` in the Parity repository). Decoding only on
  the GPU reduces the exposure but does not settle it.
- LGPL compliance: libheif and libde265 as separate, replaceable DLLs in the
  extension's folder, licence texts and source offers.
- A licence for this project's own code. None is granted today: all rights reserved.
- Code signing.
