# Parity HEVC Windows Extension

HEIC/HEIF photos and HEVC video on Windows, without Microsoft's paid *HEVC Video
Extensions*. After installation, File Explorer, Photos, Photo Viewer and Paint open HEIC
photos, Photos and Paint save them, Explorer rotates them losslessly, and video players
get an HEVC decoder.

> **Licence:** GNU GPL v3 or later ([LICENSE](LICENSE)); third-party components in
> [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
> **Personal use:** HEVC is covered by patents, which the GPL does not license. The project
> is built for the author's own computer and not published; see [docs/legal.md](docs/legal.md).

## Contents

- [Features](#features)
- [Requirements](#requirements)
- [Installing](#installing)
- [Using it](#using-it)
- [Settings](#settings)
- [Troubleshooting](#troubleshooting)
- [Uninstalling](#uninstalling)
- [Building from source](#building-from-source)
- [How it works](#how-it-works)
- [Repository layout](#repository-layout)
- [Documentation](#documentation)
- [Licence](#licence)

## Features

**Viewing HEIC photos**

- **File Explorer:** thumbnails, the preview pane, and Details columns and search (date
  taken, camera, exposure, GPS) from EXIF and XMP.
- **Photos, Windows Photo Viewer, Paint** and other programs that read images through the
  Windows Imaging Component (WIC).
- **Formats:** `.heic`, `.heif` and `.hif`, single pictures and tiled grids (phone
  photos), with rotation, mirroring and cropping applied; 8- and 10-bit; alpha; HDR (PQ and
  HLG, tone-mapped to SDR); further pictures in a file as frames; ICC and nclx colour.
- **Fast:** pictures are decoded on the GPU (Direct3D 11 Video), with the libde265
  software decoder as the fallback; video frames stay on the GPU in Media Player and
  Photos; thumbnails come from the embedded thumbnail when it
  is large enough.

**Editing and saving**

- **Lossless rotation from Explorer:** Explorer's own **Rotate right** and **Rotate left**
  (toolbar and context menu) change only the rotation stored in HEIC files; the picture
  data and EXIF stay as they are. Other pictures rotate as before.
- **Save as HEIC** from Photos and Paint, and rotating in Photos and Photo Viewer, through
  Windows' own HEIF encoder with the extension's HEVC encoder (x265). These re-encode the
  picture at about the original's size and quality (above 43 dB PSNR, visually the same).
- **Metadata kept:** Photos edits keep EXIF (date, camera, GPS).

**Video**

- An **HEVC decoder for Media Foundation** for Windows' Media Player, Photos and other video
  players (8- and 10-bit), decoding on the GPU when it can (FFmpeg, Direct3D 11) and on
  all CPU cores otherwise, and an **HEVC encoder** that Windows' HEIF encoder and video apps
  can use.

**Setup**

- One setup that installs everything needed, sets up every user account of the PC, and
  uninstalls cleanly from Settings, restoring what it changed.

What is not handled, and why: [docs/limitations.md](docs/limitations.md).

## Requirements

- 64-bit Windows 10 or 11.
- Optional: a GPU with HEVC decoding through Direct3D 11 (most current Intel, AMD and NVIDIA
  GPUs), for faster decoding of large photos and video.

The setup installs the rest when it is missing: the Microsoft Visual C++ 2015-2022
Redistributable (x64), and Microsoft's free **HEIF Image Extension** from the Microsoft
Store, which Paint and Photos read and save HEIC through.

## Installing

1. Get the setup:
   - from the repository's **Releases** page: `ParityHevcExtension-<version>-Setup.exe`
     (each release lists its files and checksums), or
   - by building it: `tools/Build-Installer.ps1` (see [Building from source](#building-from-source)),
     which writes `out\installer\ParityHevcExtensionSetup.exe`.
2. Run it and accept the licence; Windows asks for administrator rights. It is not
   code-signed, so SmartScreen may warn first ("More info" > "Run anyway").
3. Nothing needs to be closed, before or after. Programs that were already running (Explorer,
   Photos, Firefox) keep using what they had until restarted; sign out and in to switch them
   all to the new version at once.

Other user accounts are set up at their next sign-in. Silent installation:
`ParityHevcExtensionSetup.exe /quiet`. The MSI alone (`ParityHevcExtension.msi`) is for
`msiexec` and managed installs on PCs that already have the Visual C++ runtime. Details:
[installer/README.md](installer/README.md).

## Using it

| To | Do |
|---|---|
| See HEIC thumbnails, previews and details | Nothing: Explorer shows them. |
| Open a HEIC photo | Double-click, or open it in Photos, Photo Viewer, Paint or any WIC-based program. |
| Rotate without quality loss | In Explorer, select the photos > **Rotate left** or **Rotate right** (toolbar or right-click menu). |
| Save a picture as HEIC | Photos or Paint > *Save as* > HEIC. |
| Rotate in Photos or Photo Viewer | As usual; the photo is re-encoded (rotate in Explorer to keep it bit-exact). |
| Play HEVC video | Media Player or another Media Foundation player. |

## Settings

Optional registry values, all under `Software\Parity\HEVC Extension`:

| Value | Where | Type | Effect |
|---|---|---|---|
| `HardwareDecoding` | HKLM | DWORD | `0` turns GPU decoding off, for photos and video (applies to the next file opened). |
| `EncoderQpOffset` | HKCU or HKLM | DWORD | How much coarser than Windows asks the HEVC encoder saves: default `5` (saved photos keep about their original size); `0` uses Windows' setting, which makes files 35-60 % larger; may be negative. |
| `MicrosoftDecoderApps` | HKCU or HKLM | multi-string | Programs that read HEIC through Microsoft's decoder instead, so that their edits keep EXIF; default `Photos.exe`; empty turns it off. |

## Troubleshooting

- **A program shows no HEIC, or saving writes an empty file:** it was running before the
  installation. Restart it; Photos keeps running in the background, so end it in Task
  Manager (or sign out).
- **Which decoder a program gets:** `tools/Show-WicDecoders.ps1 photo.heic`.
- **Diagnostic events** (decoders, timings, errors; no file names): `tools/Trace.ps1`,
  from an elevated prompt, while using the program.

## Uninstalling

Settings > Apps > Installed apps > **Parity HEVC Extension** > Uninstall (or
`ParityHevcExtensionSetup.exe /uninstall /quiet`). This removes the extension and its
registrations and restores what it replaced. The Visual C++ runtime and the HEIF Image
Extension stay, since other programs use them. Without the extension, Windows again needs
Microsoft's paid HEVC Video Extensions for HEIC.

## Building from source

**Prerequisites:** Visual Studio 2022 or Build Tools 2022 (17.10 or later) with the
*Desktop development with C++* workload and the Windows SDK, and PowerShell 7
([docs/requirements.md](docs/requirements.md)). vcpkg comes from `VCPKG_ROOT` or the copy
bundled with Visual Studio; the .NET SDK for the installer is installed for the current user
when missing.

```powershell
tools/Build.ps1 -Test                    # Release build and unit tests (out\bin\x64\Release)
tools/Build.ps1 -Configuration Debug     # Debug build
tools/Build-Installer.ps1                # setup and MSI (out\installer)
```

The first build compiles the dependencies (FFmpeg, libheif, libde265, x265, WIL, GoogleTest)
through vcpkg ([vcpkg.json](vcpkg.json)), which takes a while (FFmpeg alone about 15
minutes). `ParityHevcExtension.sln` also opens in Visual Studio.

**Versions and releases:** the version (`MAJOR.MINOR.PATCH`) is kept only in `version.txt`;
every build adds the number of commits as a fourth part (for example `0.2.0.57`), which the
binaries, the setup and Settings > Apps all show. To release, run *Actions > Release* on
GitHub (it picks the next version itself), or `tools/Bump-Version.ps1 0.2.0 -Push` locally;
the *Release* workflow then builds and
publishes the setup, the MSI and checksums, after checking that the tag, `version.txt` and
the built files agree. *Actions > Installer* builds and tests a setup without releasing it
([installer/README.md](installer/README.md#versioning-and-releases)).

**Development tools** (in `tools/` and `out\bin\x64\Release`):

| Tool | Purpose |
|---|---|
| `tools/Bump-Version.ps1 X.Y.Z [-Push]` | Set the version for a release, commit and tag it (and push, which starts the release). |
| `tools/Install.ps1`, `tools/Uninstall.ps1` | Install the build output directly, without the setup (elevated; not together with the setup). |
| `WicDecodeCheck.exe [--png dir] files...` | Decode through WIC and compare with libheif. |
| `DecodeBench.exe files...` | Compare and time GPU and CPU decoding (the pixels must be identical). |
| `HeifEncodeCheck.exe [--hook ParityHevc.dll] files...` | Save through Windows' HEIF encoder as the apps do, and measure size, time and PSNR; `--hook` uses a build's encoder without installing it. |
| `tools/New-TestImages.ps1` | Make the test pictures and videos in `tests/data`. |
| `tools/Fuzz.ps1`, `tools/Run-AppVerifier.ps1`, `tools/Trace.ps1` | Fuzzing, Application Verifier and ETW tracing. |

## How it works

```mermaid
flowchart LR
    apps["Explorer, Photo Viewer,<br/>other WIC programs"] --> wic["Windows Imaging Component"]
    wic --> heif["ParityHeif.dll<br/>WIC decoder + metadata"]
    heif --> libheif["libheif"] --> hevc["HEVC decoding:<br/>GPU (D3D11 video) or libde265"]
    paint["Paint, Photos"] --> msheif["Microsoft's HEIF decoder<br/>and encoder"]
    msheif --> mf["Media Foundation"] --> hevcdll["ParityHevc.dll<br/>HEVC decoder (FFmpeg: GPU or CPU)<br/>HEVC encoder (x265)"]
    players["Video players"] --> mf
    explorer["Explorer Rotate right / left"] --> wrapper["ParityHeif.dll<br/>stands in for Photo Viewer's handler"]
    wrapper --> rotate["ParityRotate.exe<br/>lossless rotation"]
```

- `ParityHeif.dll` registers as a WIC decoder for `.heic`, `.heif` and `.hif`; Windows' own
  photo thumbnail and property handlers then work for HEIC through WIC.
- `ParityHevc.dll` registers an HEVC decoder and encoder with Media Foundation and makes them
  each user's preferred ones, which Microsoft's HEIF extension needs before it uses them.
- Explorer's rotate commands are Windows Photo Viewer's handler; for each user, `ParityHeif.dll`
  stands in for it and rotates HEIC files with `ParityRotate.exe`, which rewrites only the HEIF
  rotation property and replaces the file safely.

Details: [docs/architecture.md](docs/architecture.md).

## Repository layout

```
src/Common/          shared code: HEIF reading, HEVC bitstream, colour, rotation, GPU decoding
src/WicCodec/        ParityHeif.dll: WIC decoder, metadata, Explorer registration
src/HevcDecoderMft/  ParityHevc.dll: HEVC decoder and encoder for Media Foundation
src/RotateTool/      ParityRotate.exe: lossless rotation for Explorer's rotate commands
src/SetupHelper/     ParitySetupHelper.exe: installs the HEIF Image Extension during setup, and
                     moves loaded DLLs aside so that nothing has to be closed
installer/           WiX projects: the MSI and the setup bundle
tests/UnitTests/     GoogleTest unit tests
tests/Integration/   WicDecodeCheck and scripts that decode through WIC and the shell
tests/Tools/         HeifMux, DecodeBench, HeifEncodeCheck
tests/Fuzz/          libFuzzer targets
tests/data/          generated test pictures and videos
tools/               build, install, diagnostic and test scripts
triplets/            vcpkg triplet for the AddressSanitizer build
.github/             GitHub workflows (installer, release) and the release notes template
docs/                documentation
samples/             local test photos (not committed)
```

## Documentation

| Document | Content |
|---|---|
| [Requirements](docs/requirements.md) | What the extension must do; development and run-time environment |
| [Architecture](docs/architecture.md) | Components, Windows integration, data flow, registration |
| [Plan](docs/plan.md) | Phases, deliverables and their checks |
| [Limitations](docs/limitations.md) | Known limits, findings about Windows, risks |
| [Legal](docs/legal.md) | Licence and patents |
| [Installer](installer/README.md) | What the setup does; GitHub workflows |
| [Decision records](docs/adr/README.md) | Toolchain and design decisions |

## Licence

Copyright (C) 2026 bitcooker. This program is free software: you can redistribute it
and/or modify it under the terms of the GNU General Public License as published by the
Free Software Foundation, either version 3 of the License, or (at your option) any later
version. It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See [LICENSE](LICENSE).

It includes x265 (GPL-2.0-or-later), FFmpeg (LGPL-2.1-or-later), libheif (LGPL-3.0-or-later),
libde265 (LGPL-3.0-only) and the Windows Implementation Libraries (MIT):
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md). HEVC patents are not covered by any of
these licences: [docs/legal.md](docs/legal.md).
