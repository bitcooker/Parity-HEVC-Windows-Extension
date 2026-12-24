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

## Phase 9: Lossless rotation

Can follow phase 4 directly; it does not depend on phases 5 to 8.

- Trace which WIC interfaces Photo Viewer (and Explorer's rotate command, if it uses
  WIC) call to save a rotation; implement only those, likely a fast metadata encoder
  (`IWICFastMetadataEncoder`) for HEIF.
- Rotation and mirroring are stored by rewriting the primary picture's `irot` and `imir`
  properties; the HEVC data is not touched, so nothing is recompressed. EXIF orientation
  stays 1.
- Safe writing: write a complete new file next to the original, then replace it
  atomically (`ReplaceFileW`); keep timestamps; never leave a half-written file. Files
  whose layout cannot be updated safely are refused rather than risked.
- **Check:** rotating in Photo Viewer saves; the result decodes upright in our decoder,
  in libheif and in Parity; the HEVC data is byte-identical before and after; repeated
  rotation returns to the original; a failure part-way leaves the original intact.

## Phase 10: Writing HEIC

Can follow phase 6; it shares phase 9's safe writing. Saving from the Photos app is the
goal: today "Save as" HEIC there writes an empty (0-byte) file, because Windows' built-in
HEIF encoder needs the HEVC encoder from Microsoft's paid extension.

- **First, trace who can be reached**, as phase 4 did for decoding: which encoder Photos'
  "Save as" uses (WinRT `BitmapEncoder` with `HeifEncoderId`, or WIC by container), and
  whether a third-party encoder registered for the HEIF container is ever chosen.
  Windows' built-in codecs bypassed ours for decoding in Paint, so the same may happen
  here. Present the findings and the options (a WIC encoder, a Media Foundation HEVC
  encoder that Windows' own HEIF encoder accepts, or an Explorer "Convert to HEIC"
  command) before building.
- **WIC encoder** (`IWICBitmapEncoder`, `IWICBitmapFrameEncode`) for `.heic`: 8-bit
  pictures from `32bppBGR`/`BGRA` (alpha as an auxiliary picture), quality from WIC's
  `ImageQuality` option, ICC profile, EXIF and XMP (`IWICMetadataBlockWriter`),
  orientation stored as HEIF transformations, an embedded thumbnail. libheif writes the
  container.
- **HEVC encoding:** the GPU's hardware encoder through Media Foundation (the reference
  machine has *Intel Hardware H265 Encoder MFT*, shipped with the graphics driver, not
  with Microsoft's extension), wrapped as a libheif encoder plugin; a software encoder
  (x265 or kvazaar through libheif) for machines without one. Large pictures are coded
  as grids of 512 x 512 tiles, as phones do.
- Safe writing as in phase 9: the caller's stream receives a complete file or an error,
  never a partial one.
- **Check:** "Save as" HEIC from Photos (or the reachable path found above) writes a
  file that decodes in our decoder, libheif, Parity and on an iPhone; quality at
  default settings is visually lossless (PSNR against the source above 40 dB); EXIF
  (date, camera, GPS) and the ICC profile survive; a 12-megapixel save takes under 2 s.
