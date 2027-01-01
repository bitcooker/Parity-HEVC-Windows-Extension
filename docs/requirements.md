# Requirements

## Functional requirements

Priorities: **M** must, **S** should, **C** could.

| ID | Requirement | Priority |
|---|---|---|
| F1 | Decode the primary picture of HEIC/HEIF files with HEVC coding, including grid (tiled) pictures, through WIC | M |
| F2 | Apply HEIF transformations (rotation, mirroring, cropping) so pictures display upright | M |
| F3 | Recognise files by content (ftyp brands `heic`, `heix`, `mif1`, ...) and by extension `.heic`, `.heif`, `.hif` | M |
| F4 | Explorer thumbnails for HEIC files | M |
| F5 | Explorer details (date taken, camera, exposure, GPS, dimensions) from EXIF and XMP | M |
| F6 | Colour: embedded ICC profiles exposed to WIC; nclx-described pictures converted to sRGB | M |
| F7 | Open in the classic Windows Photo Viewer and Paint | M |
| F8 | Open in the modern Photos app | S (works; phase 4) |
| F9 | Fast thumbnails: use the embedded HEIF thumbnail or scaled decoding instead of a full decode | S |
| F10 | 10-bit pictures, delivered as 16-bit-per-channel WIC formats | S |
| F11 | GPU (hardware) HEVC decoding, with software fallback | C |
| F12 | Additional pictures as extra WIC frames | C |
| F13 | HEVC decoding for video apps (a Media Foundation decoder) | C |
| F14 | Writing HEIC: save as HEIC from Windows apps such as Photos (WIC encoder, phase 10) | S |
| F15 | Rotate HEIC files losslessly from Explorer (HEIF transformation properties only, phase 9); rotating in viewers re-encodes through phase 10 | S |

## Quality requirements

| ID | Requirement |
|---|---|
| Q1 | **Robustness.** The codec runs inside Explorer and other processes. It must never crash or hang its host: no exceptions across COM boundaries, all errors returned as `HRESULT`s, memory and size limits enforced. |
| Q2 | **Security.** Treat every file as hostile: bounds-checked parsing (libheif security limits), fuzz testing, AddressSanitizer builds. |
| Q3 | **Performance.** A 12-megapixel thumbnail in under 150 ms, a full 48-megapixel decode in under 1.5 s on the reference machine (below). Explorer folder views stay responsive. |
| Q4 | **Coexistence.** Installing or removing the extension must not break Microsoft's HEIF Image Extension or other codecs. Uninstalling restores the previous state. |
| Q5 | **Diagnosability.** TraceLogging (ETW) events for each decode, readable with standard Windows tools. |
| Q6 | **Maintainability.** C++20, Microsoft-recommended libraries, unit tests for all logic outside the COM layer. |

## Run-time environment

| Item | Requirement |
|---|---|
| Operating system | Windows 11 (22H2 or later), x64. Windows 10 22H2 x64 should work but is not tested. |
| Rights | Administrator, once, to register the codec for all users (HKLM) |
| GPU (for F11) | HEVC Main/Main 10 decoding through Direct3D 11 Video, such as Intel Iris Xe |
| Reference machine | The author's laptop: Intel Core with Iris Xe graphics and an NVIDIA T500 |

Not supported: 32-bit (x86) host processes and ARM64 Windows. Either can be added later by
building and registering another copy of the DLL.

## Development environment

| Tool | Version | Purpose |
|---|---|---|
| Visual Studio 2022 or Build Tools 2022 | 17.10 or later, workload *Desktop development with C++* | MSVC (v143), MSBuild, debugger, AddressSanitizer, libFuzzer |
| Windows SDK | 10.0.22621.0 or later | WIC, Shell, Media Foundation and Direct3D 11 headers; `signtool` |
| vcpkg | bundled with Visual Studio, manifest mode | FFmpeg, libheif, libde265, x265, WIL, GoogleTest |
| Git | any recent | |
| PowerShell | 7 | build, install, test and diagnostic scripts |
| Optional | Windows Performance Recorder/Analyzer, Process Monitor | tracing and troubleshooting |

Why these: see [ADR 0001](adr/0001-toolchain.md).

### Libraries

| Library | Use | Licence |
|---|---|---|
| [libheif](https://github.com/strukturag/libheif) | HEIF container, grids, transformations, colour conversion | LGPL-3.0 |
| [libde265](https://github.com/strukturag/libde265) | Software HEVC decoding of photos | LGPL-3.0 |
| [FFmpeg](https://ffmpeg.org) (libavcodec) | HEVC video decoding, software and Direct3D 11 | LGPL-2.1+ |
| [WIL](https://github.com/microsoft/wil) | Windows Implementation Libraries: RAII handles, `HRESULT` error handling, TraceLogging | MIT |
| WRL | COM classes and class factories; part of the Windows SDK | Windows SDK licence |
| [GoogleTest](https://github.com/google/googletest) | Unit tests (tests only) | BSD-3-Clause |

The libraries are linked statically into one DLL (vcpkg triplet `x64-windows-static-md`),
so no third-party DLLs are loaded into host processes. The LGPL allows this when users can
rebuild with their own version of a library, which the complete source under the GPL
provides; see [legal.md](legal.md).
