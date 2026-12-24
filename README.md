# Parity HEVC Windows Extension

Native HEIC/HEIF support for Windows, without Microsoft's *HEVC Video Extensions*.

Once installed, Windows components and apps that read images through the Windows
Imaging Component (WIC) can open HEIC photos: File Explorer thumbnails, previews and
details, the **Photos** app, the classic Windows Photo Viewer, and other WIC-based
programs. Paint, which insists on Microsoft's own HEIF decoder, and video players get an
HEVC decoder for Media Foundation (see [docs/limitations.md](docs/limitations.md)).

> **Personal use only.** This project is built for use on the author's own computer.
> It contains an HEVC decoder, and HEVC is covered by patents. Do not distribute
> binaries. See [docs/legal.md](docs/legal.md).

## Status

Phases 1 to 8 done (phase 7's long fuzzing run pending). `ParityHeif.dll` decodes HEIC files through WIC: single pictures and
grids, with rotation, mirroring and cropping applied; 8- and 10-bit, alpha, HDR (PQ and
HLG, tone-mapped to SDR), further pictures as frames; ICC and nclx colour handling. Large
pictures are decoded on the GPU (Direct3D 11 Video), with libde265 as the fallback. It
exposes EXIF and XMP metadata for Explorer's Details columns,
and serves thumbnails from the embedded HEIF thumbnail or a scaled decode. The Photos
app uses it. `ParityHevc.dll`, a Media Foundation HEVC decoder, lets video players and Paint (through Microsoft's HEIF decoder) decode HEVC too; its HEVC encoder (x265) lets Photos, Paint and Photo Viewer save HEIC.
Explorer's context menu gets "Rotate right (lossless)" and "Rotate left (lossless)"
(`ParityRotate.exe`), which change only the HEIF rotation property, not the picture data.
[docs/plan.md](docs/plan.md) lists the phases and the check that closes each one;
[docs/limitations.md](docs/limitations.md) lists what is not handled yet.

## How it works

```mermaid
flowchart LR
    apps["Explorer, Photos, Photo Viewer, ..."] --> wic["Windows Imaging Component"]
    wic --> codec["ParityHeif.dll<br/>WIC decoder + metadata"]
    explorer["Explorer thumbnails and details"] --> builtin["Windows photo thumbnail and<br/>property handlers"] --> wic
    codec --> libheif["libheif (HEIF container)"] --> hevc["HEVC decoding:<br/>D3D11 video (GPU)<br/>libde265 (software)"]
```

One COM DLL registers as a WIC decoder for `.heic`, `.heif` and `.hif`. Windows' own
photo thumbnail and property handlers then work for HEIC through WIC, so Explorer needs
no separate shell extension. Details: [docs/architecture.md](docs/architecture.md).

## Documentation

| Document | Content |
|---|---|
| [Requirements](docs/requirements.md) | What the extension must do, and the development and run-time environment |
| [Architecture](docs/architecture.md) | Components, Windows integration points, data flow, threading |
| [Plan](docs/plan.md) | Phases, deliverables and acceptance checks |
| [Limitations](docs/limitations.md) | Known and expected limits, open questions, risks |
| [Legal](docs/legal.md) | Licences and patents for personal use |
| [Decision records](docs/adr/README.md) | Toolchain and design decisions |

## Repository layout

```
src/Common/          shared code: HEIF reading, colour, pixel conversion, logging
src/WicCodec/        ParityHeif.dll: WIC decoder, frame, metadata reader, registration
src/HevcDecoderMft/  ParityHevc.dll: HEVC video decoder and encoder for Media Foundation
src/RotateTool/      ParityRotate.exe: lossless rotation, run from Explorer's context menu
src/SetupHelper/     ParitySetupHelper.exe: installs Microsoft's HEIF Image Extension during setup
installer/           WiX projects: the MSI and the setup bundle (tools/Build-Installer.ps1)
tests/UnitTests/     GoogleTest unit tests for src/Common and the codec classes
tests/Integration/   WicDecodeCheck and scripts that decode through WIC and the shell
tests/data/          generated test pictures (tools/New-TestImages.ps1)
tests/Tools/HeifMux/ wraps raw HEVC into HEIF, for test pictures Parity cannot make
tests/Tools/DecodeBench/ compares and times GPU and CPU decoding
tests/Fuzz/          libFuzzer targets (tools/Fuzz.ps1)
triplets/            vcpkg triplet for the AddressSanitizer build of the dependencies
tools/               install, uninstall and diagnostic scripts
samples/             local test images (not committed)
docs/                documentation
```

## Building

Requires Visual Studio 2022 or Build Tools 2022 (17.10 or later) with the *Desktop
development with C++* workload, the Windows SDK, and PowerShell 7; see
[docs/requirements.md](docs/requirements.md).

```powershell
tools/Build.ps1 -Test            # Release build and unit tests
tools/Build.ps1 -Configuration Debug
```

The first build installs libheif, libde265, WIL and GoogleTest through vcpkg (manifest
[vcpkg.json](vcpkg.json)), which takes several minutes. vcpkg is taken from `VCPKG_ROOT`,
or else the copy bundled with Visual Studio. Output goes to `out\bin\x64\<Configuration>`.
The solution `ParityHevcExtension.sln` also opens in Visual Studio.

## Installing

Build the setup and run it:

```powershell
tools/Build-Installer.ps1        # out\installer\ParityHevcExtensionSetup.exe (and the MSI)
```

`ParityHevcExtensionSetup.exe` installs the Visual C++ runtime when needed, the extension
(an MSI, removable from Settings > Apps) and Microsoft's HEIF Image Extension from the
Microsoft Store when it is missing. Every user account is set up at its next sign-in.
Restart Explorer, Photos and Paint afterwards. Details: [installer/README.md](installer/README.md).

For development, the scripts install the build output directly instead (from an elevated
PowerShell 7; not together with the setup):

```powershell
tools/Install.ps1                # copy to %ProgramFiles%\Parity HEVC Extension, register
tools/Show-WicDecoders.ps1       # list HEIF decoders as WIC sees them
tools/Show-WicDecoders.ps1 photo.heic   # which decoder WIC picks for a file
tools/Uninstall.ps1
```

Compare decoding of real photos with libheif's, without installing:

```powershell
out\bin\x64\Release\WicDecodeCheck.exe --png out\png samples
```

Compare and time GPU and CPU decoding (the pixels must be identical):

```powershell
out\bin\x64\Release\DecodeBench.exe (Get-ChildItem samples\*.heic).FullName
```

GPU decoding is on by default. To turn it off, set the DWORD `HardwareDecoding` to 0
under `HKLM\SOFTWARE\Parity\HEVC Extension`; it applies to the next file opened.
