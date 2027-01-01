# Plan

Each phase ends with an acceptance check, and the next phase starts only when it passes.
The riskiest question, whether the modern Photos app can use the extension, is answered
in phase 4, before the optional work.

## Phase 0: Foundation

- Repository, documentation, decision records, folder structure.
- **Check:** requirements, architecture, plan and limitations reviewed.

## Phase 1: Build skeleton

- Visual Studio solution `ParityHevcExtension.sln` with three projects: `Common`
  (static library), `WicCodec` (DLL) and `UnitTests` (GoogleTest).
- `Directory.Build.props`: C++20, `/W4 /WX /permissive- /sdl /guard:cf /Qspectre`, the
  static vcpkg triplet, shared output folders.
- `vcpkg.json` manifest: libheif (feature `libde265`, no default features), WIL and
  GoogleTest, with a pinned baseline.
- COM DLL with a WRL module, `DllGetClassObject`, `DllCanUnloadNow`, an empty decoder
  class, and registration that writes the WIC entries.
- `tools/Build.ps1`, `tools/Install.ps1`, `tools/Uninstall.ps1`,
  `tools/Show-WicDecoders.ps1`.
- **Check:** a clean clone builds with one command; the DLL registers and unregisters
  cleanly; WIC lists the decoder.

## Phase 2: Software decoding

- `Common`: stream-backed libheif reader, primary picture, transformations, 8-bit YCbCr
  to BGR conversion, ICC and nclx handling, security limits.
- `WicCodec`: `IWICBitmapDecoder` and `IWICBitmapFrameDecode` (size, resolution, pixel
  format, `CopyPixels`, colour contexts).
- Unit tests with generated HEIC files: single picture, grid, each orientation, ICC.
- **Check:** iPhone, Samsung and Parity-made HEIC files (including 48-megapixel grids)
  decode correctly through WIC in a test program and the classic Photo Viewer; output
  matches libheif's reference decode. (Paint, planned here, decodes pixels with
  Microsoft's decoder directly and moved to phase 4; see
  [limitations.md](limitations.md).)

## Phase 3: Explorer

- `IWICMetadataBlockReader` exposing EXIF and XMP, with orientation reported as 1.
- `IWICBitmapSourceTransform` and the HEIF thumbnail fast path.
- Registration of Windows' thumbnail and property handlers for `.heic`, `.heif`, `.hif`.
- **Check:** thumbnails, preview pane and Details columns (date taken, camera, GPS) in
  Explorer; a folder of 500 photos scrolls without stalls; Q3 timings met.

## Phase 4: Photos app

- Find out which decoder the Photos app and Paint use with both decoders installed,
  using ETW traces and Process Monitor. Both are packaged apps; Paint decodes pixels with
  Microsoft's HEIF decoder even though WIC offers ours (phase 2 finding).
- Try the options: WIC decoder ordering, registration values, and behaviour with
  Microsoft's HEIF extension disabled.
- **Check:** a written result in [limitations.md](limitations.md): Photos works, works
  with a known setting, or cannot use the extension. Later phases are adjusted.

## Phase 5: Picture quality

- 10-bit pictures as 64-bit WIC formats; HDR transfer functions tone-mapped to SDR.
- Alpha; additional pictures as extra frames.
- **Check:** 10-bit and HDR samples display correctly without banding compared with the
  reference decode.

## Phase 6: GPU decoding (optional)

- HEVC parameter-set and slice-header parsing; Direct3D 11 Video decoding of tiles;
  fallback to libde265.
- **Check:** output matches libde265 within rounding; full decodes faster on Iris Xe; no
  regression when the GPU is unavailable.
- **Done.** Output is identical to libde265's; full decodes of the sample photos take 55
  to 80 % of the time (details in [architecture.md](architecture.md)). Unsupported
  pictures and failures fall back to libde265, and `HardwareDecoding=0` turns it off.

## Phase 7: Hardening

- libFuzzer target for `Common` (MSVC `/fsanitize=fuzzer,address`) with a corpus of
  sample files.
- Application Verifier and AddressSanitizer runs of the WIC test program.
- TraceLogging events; behaviour under low memory.
- **Check:** fuzzing without findings until coverage stops growing: `FuzzHeifFile` until
  it has found nothing new for 2 hours (`tools/Fuzz.ps1 -PlateauHours 2`, typically an
  overnight run), the other targets likewise; clean verifier runs. A fixed 24 hours, the
  usual rule of thumb, was dropped: the targets saturate at very different speeds
  (`FuzzMetadata` in minutes), and libheif and libde265 are fuzzed continuously by
  OSS-Fuzz anyway.
- **Status.** Built: fuzz targets with instrumented dependencies, AddressSanitizer build,
  TraceLogging events, low-memory test, scripts for tracing and Application Verifier.
  Clean so far: unit tests and `WicDecodeCheck` under ASan; Application Verifier (unit
  tests, `WicDecodeCheck` with and without `--metadata` on the test pictures and photos);
  `FuzzHeifFile` for 1 hour with 3 workers and 50 minutes with 4 (420,000 inputs,
  coverage still rising slowly), a minute each of the other targets; memory caps from 96
  MB to 1.5 GB. Low-memory testing found that Intel's driver ends the process when out of
  memory, so the GPU now needs headroom. Open: fuzzing until coverage stops growing
  (`tools/Fuzz.ps1 -PlateauHours 2 -Workers 4`, overnight).

## Phase 8: Video (optional)

- A Media Foundation HEVC decoder (`IMFTransform`) so that Microsoft's HEIF extension
  and video players work. Phase 4 found that Paint (and WinRT apps using
  `BitmapDecoder.CreateAsync`) decode HEIC only through Microsoft's HEIF decoder, so this
  is also the only way to reach them; first check that a desktop-registered MFT is
  visible to packaged Paint.
- **Check:** HEVC videos play in Media Player; Microsoft's HEIF extension decodes photos;
  Paint opens HEIC.
- **Done.** `ParityHevc.dll`, a software Media Foundation decoder (libde265). Media
  Player plays HEVC video (1080p at about 40 frames per second while the machine was
  busy), Microsoft's HEIF decoder decodes photos through it and Paint opens HEIC. Paint
  needs a per-user preferred-decoder entry, which installation writes; how Media
  Foundation picks decoders is in [limitations.md](limitations.md).
- **Later:** software decoding made seeking slow (keyframes several seconds apart), so
  video decoding moved to FFmpeg, on the GPU when it can
  ([adr/0004](adr/0004-ffmpeg-video-decoding.md)).

## Phase 9: Lossless rotation

Can follow phase 4 directly; it does not depend on phases 5 to 8.

- **Finding:** Photo Viewer does not rotate losslessly. Traced inside its process, it
  creates Windows' built-in HEIF encoder (`CreateEncoder(GUID_ContainerFormatHeif)`),
  rotates the decoded pixels with a flip-rotator and re-encodes the whole picture, which
  fails without an HEVC encoder (phase 10 fixes that, as a lossy re-encode). Photos'
  and Paint's "Save as" use the same encoder. No WIC interface of a decoder is involved,
  so a fast metadata encoder would not be used.
- **So lossless rotation is our own Explorer command:** "Rotate right (lossless)" and
  "Rotate left (lossless)" in the context menu of `.heic`, `.heif` and `.hif` files
  (Windows 11: under "Show more options"), run by a small program installed with the
  DLL (`ParityRotate.exe`).
- Rotation and mirroring are stored by rewriting the HEIF transformation properties
  (`irot`, combined with an existing `imir`) of the primary picture and its thumbnails;
  the HEVC data is not touched, so nothing is recompressed. Item locations after the
  `meta` box move by the size change and are updated. EXIF orientation stays as it is.
- Safe writing: write a complete new file next to the original, check that it opens and
  decodes, then replace the original (`ReplaceFileW`, which keeps the creation time and
  attributes); never leave a half-written file. Files whose layout cannot be updated
  safely are refused rather than risked.
- **Check:** rotating from Explorer saves; the result decodes rotated in our decoder and
  libheif; the HEVC data is byte-identical before and after; four rotations return to
  the original orientation; a failure part-way leaves the original intact.
- **Status.** Built: `RotateLossless` in Common (27 unit tests), `ParityRotate.exe`, the
  Explorer commands and their installation. On copies of the test pictures and the
  photos, four right turns give pixel-identical decodes for all 23 files; one turn
  matches the original rotated, within 1 level for 4:2:0 photos (chroma upsampling
  rounding in the decoder). Installed, Explorer lists both commands for HEIC files, and running "Rotate right (lossless)" through the shell turned a 4032x3024 photo to 3024x4032 in place.
- **Later:** users kept rotating with Explorer's own buttons, which re-encode, so those
  replaced the "(lossless)" commands: a per-user registration of Photo Viewer's rotate
  handler puts `ParityHeif.dll` in front of it (see [architecture.md](architecture.md)).
  Checked in Explorer: the toolbar and the menu command turn HEIC files losslessly and
  keep EXIF, JPEG files still rotate through Photo Viewer, and mixed selections do both.

## Phase 10: Writing HEIC

Can follow phase 8. Saving from Windows apps is the goal: today "Save as" HEIC in Photos
and Paint, and rotating in Photo Viewer, fail (Photos writes an empty, 0-byte file)
because Windows' built-in HEIF encoder needs an HEVC encoder.

- **Finding (phase 9):** Windows' HEIF encoder enumerates Media Foundation video encoders
  with `MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER_APPROVED_ONLY` for output
  `HEVC` and `HVCF`. Intel's hardware encoder is asynchronous and is not considered. As in
  phase 8, a synchronous encoder registered with `MFTRegister` and preferred for the user
  (`HKCU\...\Transforms\PreferredByOutputType`) should be accepted.
- **HEVC encoder for Media Foundation** (`IMFTransform`, synchronous) with x265: NV12 and
  I420 input (and whatever Windows' HEIF encoder offers), quality and bit rate from the
  codec API properties it sets, intra-only output for still pictures, Annex B output with
  parameter sets. Windows' HEIF encoder keeps writing the container, EXIF and thumbnails.
- x265 is GPL-2.0-or-later, so the DLL is too; see [legal.md](legal.md).
- **Check:** "Save as" HEIC from Photos and Paint writes a file that decodes in our
  decoder, libheif and on an iPhone; rotating in Photo Viewer saves; quality at default
  settings is visually lossless (PSNR against the source above 40 dB); EXIF survives; a
  12-megapixel save takes under 3 s.
- **Status.** Built: the x265 encoder in `ParityHevc.dll`, registered as the user's
  preferred HEVC encoder, and `HeifEncodeCheck`, which saves through Windows' HEIF
  encoder like the apps (with `--hook`, before installation). Through Windows' HEIF
  encoder at its default setting: 12-megapixel photos in about 1 s at 47 to 48 dB, 32 to
  37 megapixels in 2.5 to 4 s at 45 dB, all decoded by libheif. Findings in
  [limitations.md](limitations.md): 512 x 512 tiles on six encoders at once, and BT.709
  conversion under a BT.601 label. Installed: "Save as" HEIC from a JPEG works in Photos
  and Paint (after restarting them). Re-saving no longer inflates photos: QP 5 coarser
  than requested keeps them at about their original size (see limitations.md); checked after installation by rotating in Photo Viewer. EXIF: kept by Paint; lost by Photos while it read through our decoder, because Windows' HEIF encoder copies metadata only from Microsoft's decoder, so Photos now uses that one (see limitations.md). Open: confirming EXIF after a Photos edit with the new version;
  an iPhone.

## Phase 11: Installer

- A standard Windows setup instead of the development scripts: an MSI (WiX Toolset 5)
  inside a setup bundle (`ParityHevcExtensionSetup.exe`) that also installs the Visual C++
  runtime when needed and Microsoft's HEIF Image Extension from the Microsoft Store
  (winget) when it is missing. Built by `tools/Build-Installer.ps1`; details in
  [installer/README.md](../installer/README.md).
- Registration stays in the DLLs; `ParityHevc.dll` gained `DllInstall` with a machine part
  (as LocalSystem) and a user part, which Active Setup runs for every user at sign-in, so
  Paint, Photos and saving HEIC work for all accounts, not only the installing one.
- **Check:** the setup installs on a machine with the scripts' installation removed;
  thumbnails, Photos, Paint (open and save), Photo Viewer and the Explorer rotate commands
  work; a second user account works after signing in; uninstalling from Settings leaves no
  files and restores the registry; installing a newer build over an older one works.
- **Status.** Built: the MSI and bundle build without validation warnings; the MSI's
  sequence and commands were checked in its tables; `DllInstall` user part and the HEIF
  extension helper were run here. Installed and uninstalled from Settings on this machine: the setup works; uninstalling removed the files, all registrations, the rotate commands, Active Setup and the user's preferred entries, and left only empty Media Foundation category keys, which unregistration now deletes too (confirmed by a second install and uninstall, which left nothing behind). A manual GitHub workflow (`.github/workflows/installer.yml`) builds, tests and uploads the setup on a Windows runner: about 23 minutes the first time (dependencies), 3 minutes with vcpkg's cache. First release: v0.1.0 (build 0.1.0.41), published by the release workflow. Open: a second user account; upgrading over an older build.