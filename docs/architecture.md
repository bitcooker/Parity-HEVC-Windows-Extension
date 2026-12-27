# Architecture

## Integration points

Windows reads images through the **Windows Imaging Component (WIC)**. An application
asks WIC for a decoder; WIC picks one from the registry by matching the file's content
against each decoder's registered byte patterns, and the decoder returns pixels and
metadata through COM interfaces. Shell features build on WIC.

| Integration | How | Built by this project |
|---|---|---|
| Decoding in any WIC app | A WIC decoder registered in the decoder category `{7ED96837-96F0-4812-B211-F13C24117ED3}` for `GUID_ContainerFormatHeif`, with byte patterns for the HEIF `ftyp` brands | Yes: `ParityHeif.dll` |
| Explorer thumbnails | Windows' photo thumbnail provider `{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}`, registered for `.heic` under `SystemFileAssociations`; it decodes through WIC | Registration only |
| Explorer details, search, sorting | Windows' photo property handler `{a38b883c-1682-497e-97b0-0a3a9e801682}`; it reads EXIF/XMP through WIC metadata | Registration only |
| Photos app | Reads HEIC through Microsoft's HEIF decoder and our video decoder: `ParityHeif.dll` refuses its decoder class in `Photos.exe`, so that edits keep EXIF ([limitations.md](limitations.md)) | Phase 8, 10 |
| Video apps, Paint (through Microsoft's HEIF decoder) | A Media Foundation HEVC decoder (`IMFTransform`), `ParityHevc.dll` | Phase 8 |
| Lossless rotation from Explorer | Explorer's rotate commands running `ParityRotate.exe` for `.heic`, `.heif` and `.hif` | Phase 9 |

This mirrors how the CopyTrans HEIC extension integrates (inspected on the reference
machine), but reuses Windows' built-in property handler as well, so less of our code runs
inside Explorer.

### Coexistence with Microsoft's HEIF Image Extension

Microsoft's extension also provides a WIC decoder for `GUID_ContainerFormatHeif`. It
decodes HEVC through Media Foundation, which fails without the paid HEVC extension.
How WIC orders two matching decoders is not documented. Phase 4 determines which decoder
each app gets and how to make ours preferred. Uninstalling ours must leave Microsoft's
registration untouched.

## Components

```mermaid
flowchart TD
    subgraph dll["ParityHeif.dll (src/WicCodec)"]
        factory["Class factory, DllRegisterServer<br/>(WRL module)"]
        decoder["HeifDecoder<br/>IWICBitmapDecoder"]
        frame["HeifFrame<br/>IWICBitmapFrameDecode<br/>IWICBitmapSourceTransform<br/>IWICMetadataBlockReader"]
    end
    subgraph common["src/Common (static library)"]
        reader["HeifFile: open from IStream, primary picture, thumbnails"]
        pixels["Pixel conversion: YCbCr to BGR(A), 8/16-bit"]
        colour["Colour: ICC, nclx to sRGB"]
        limits["Security limits"]
        trace["TraceLogging provider"]
    end
    hevc["HEVC backends:<br/>Direct3D 11 Video (GPU)<br/>libde265 (software, fallback)"]
    factory --> decoder --> frame
    frame --> reader --> hevc
    frame --> pixels & colour
    reader --> limits
```

`src/Common` holds all logic that can be unit-tested without COM. `src/WicCodec` is a
thin COM layer: it translates WIC calls into `Common` calls, and exceptions into
`HRESULT`s (WIL `CATCH_RETURN`).

## Decoding a picture

1. **Initialize.** `IWICBitmapDecoder::Initialize` receives an `IStream`. The decoder
   reads through it (libheif reader callbacks), never by path, because WIC streams may
   be in memory or virtual. The stream's position at that point is the start of the file;
   every read seeks first, because the caller may move the shared stream in between.
2. **Open.** libheif parses the boxes within its security limits (and ours: at most
   16384 x 16384 pixels). The primary picture is frame 0; it must be HEVC-coded, directly
   or as a grid of HEVC tiles, otherwise the decoder declines the file (AVIF, for example).
   Other top-level HEVC pictures follow as frames 1, 2, ... (`HeifFile` holds the
   libheif context; each frame has a `HeifPicture`).
3. **Size and format.** `GetSize` reports the displayed size, after rotation and
   cropping. `GetPixelFormat` reports `32bppBGR` for 8-bit pictures, `32bppBGRA` (or
   `32bppPBGRA` when premultiplied) with alpha, and `64bppRGB`, `64bppRGBA` or
   `64bppPRGBA` for pictures with more than 8 bits or HDR transfer functions, so that
   gradients do not band. Scaled copies can also be requested as `32bppBGR`.
4. **Pixels.** `CopyPixels` decodes on first use and caches the result in the decoder,
   shared by its frames; later calls copy the requested rectangle. libheif decodes grid
   tiles in parallel. 8-bit 4:2:0 pictures without alpha, what phones take, are decoded
   to YCbCr and converted to RGB on all cores, sample for sample as libheif converts
   them; others are converted by libheif.
   A picture coded as one HEVC image (older Samsung phones store 37 megapixels that way)
   is decoded with libde265's own threads instead, about 3.5 times faster.
5. **Orientation.** HEIF transformations are part of the picture and are always applied.
   The EXIF orientation exposed through metadata is reported as 1 (upright), so viewers
   do not rotate a second time.
6. **Colour.** An ICC profile is returned through `GetColorContexts`, and the pixels are
   left as they are. Without one, nclx colour information with primaries other than
   BT.709 (Display P3, BT.2020) is converted to sRGB while decoding (`GamutConverter`:
   linearise, 3 x 3 matrix with Bradford white-point adaptation, clip, sRGB encode).
   libheif itself does not convert primaries. PQ and HLG pictures are tone-mapped to SDR
   in the same step (`ColourConverter`; BT.2408 reference white, BT.2390 curve), also
   when they carry an ICC profile, which is then not reported.
7. **Metadata.** The frame's `IWICMetadataBlockReader` exposes the EXIF data as an IFD
   block (`/ifd/...`, loaded like a TIFF IFD) and the XMP packet as an XMP block
   (`/xmp/...`), as Microsoft's HEIF decoder does. WIC builds the query reader from it,
   and its photo metadata policy maps `System.Photo.*` and `System.GPS.*` to these paths,
   which is what Explorer's Details columns and search read. Orientation is set to 1 in
   both blocks before WIC sees them.
8. **Thumbnails and scaled decoding.** `IWICBitmapSourceTransform::CopyPixels` with a
   smaller size, which WIC's scaler and Explorer's thumbnails use, takes the first that
   applies: the embedded HEIF thumbnail if it is at least as large and has the same
   shape; an already decoded full picture; for reductions to half size or less, a decode
   to YCbCr whose planes are box-filtered to the target size before the conversion to
   RGB, saving most of the conversion; otherwise a full decode, box-filtered.
   `GetThumbnail` returns the embedded thumbnail. Scaled pictures up to 1 megapixel of
   large ones are also remembered process-wide (the last 8, by a hash of the file):
   after a file changes (a rotation, say), Explorer asks for its thumbnail about five
   times, each time through a new decoder.

## Threading and lifetime

- Registered with `ThreadingModel=Both`. Objects are free-threaded and guard their state
  with a lock, because WIC may call them from several threads.
- The DLL counts live objects and implements `DllCanUnloadNow`, so hosts can unload it.
- No global state except libheif initialisation (once per process, which also registers
  the GPU plugin), the GPU device with its decoder pool, and the TraceLogging provider.

## Diagnostics

The DLL writes TraceLogging (ETW) events under the provider `Parity.HevcExtension`
(`{397fcabf-59de-5b48-244b-aa2307f3a1b9}`), registered while the DLL is loaded.
`tools/Trace.ps1` records and prints them. They hold sizes, timings, decoders and error
reasons, never file names or picture contents.

| Event | Fields |
|---|---|
| `FileOpened` | pictures, size, grid, pixel layout, HDR, ICC, EXIF, embedded thumbnail |
| `PictureDecoded` | kind (full, thumbnail, downscaled), size, layout, decoder, milliseconds |
| `CallFailed` | a COM method failed: exception type, error kind, message |
| `GpuFallback` | a coded picture went to libde265 instead of the GPU, and why |
| `GpuDeviceCreated`, `GpuUnavailable`, `GpuDeviceLost` | adapter, vendor and device id, Main 10 support |

`QueryCapability` probes write no events; WIC calls it for every file it considers.

## Hardening

- **Fuzzing.** libFuzzer targets in `tests/Fuzz` cover the whole decode path on any input
  (`FuzzHeifFile`: libheif, libde265, metadata, colour, scaling), the GPU path's HEVC
  parser (`FuzzHevcBitstream`) and the metadata rewriting (`FuzzMetadata`). They are built
  with AddressSanitizer, with libheif and libde265 instrumented too through the vcpkg
  triplet in `triplets/`.
- **AddressSanitizer.** `tools/Build.ps1 -Sanitize -Test` runs the unit tests, including
  the COM layer and the GPU path, under ASan; `WicDecodeCheck` from `Release-asan` does the
  same for real photos.
- **Application Verifier.** `tools/Run-AppVerifier.ps1` runs the unit tests and
  `WicDecodeCheck` with heap, handle, lock and other checks.
- **Low memory.** Allocation failures become `E_OUTOFMEMORY` at the COM boundary.
  `tests/Integration/Test-LowMemory.ps1` decodes photos under memory caps from 48 MB to
  1.5 GB. The GPU is used only with clear memory headroom, because Intel's driver ends
  the process when it runs out of memory itself.

## Hardware decoding

Direct3D 11 Video (DXVA) is the vendor-neutral, Microsoft-recommended way to use a GPU's
fixed-function HEVC decoder (`D3D11_DECODER_PROFILE_HEVC_VLD_MAIN`/`MAIN10`).

- **Plugin.** `HardwarePlugin` is a libheif decoder plugin (API version 5) with a higher
  priority than libde265, registered once per process. libheif keeps doing everything
  else (grids, alpha, transformations, YCbCr to RGB), so GPU and CPU differ only in who
  decodes the HEVC data. The plugin collects the data libheif pushes for one coded
  picture (a grid tile or a whole picture), tries the GPU, and on any failure replays it
  into libheif's libde265 plugin.
- **Parsing.** `HevcBitstream` parses the parameter sets and the first slice header
  (ITU-T H.265 7.3) to fill `DXVA_PicParams_HEVC` and, with scaling lists,
  `DXVA_Qmatrix_HEVC`. Slices go to the GPU in the short format, which lets the GPU parse
  slice headers itself. Only what HEIF photos use is accepted: one intra (IRAP) picture,
  4:2:0, 8 or 10 bits, no extension tools. A profile label above Main 10 alone does not
  matter: the SPS is read to its extension flag, as Samsung phones label their photos
  with the range extensions profile. Anything else (4:4:4, 4:0:0 alpha planes, extension
  tools, references to other pictures) goes to libde265. Values are range-checked so the
  GPU only sees well-formed parameters.
- **Device.** One Direct3D 11 device per process, on the adapter with the lowest power
  use that decodes HEVC Main (`DXGI_GPU_PREFERENCE_MINIMUM_POWER`), so laptops with a
  discrete GPU keep it asleep. Decoders with their surfaces are pooled by size, which
  grid tiles share; large surfaces are not kept. A fence event signals completion, so
  threads wait without holding the device. After a lost device (a GPU reset, which a
  hostile file might cause and which affects the whole desktop), the process decodes in
  software from then on; `DllCanUnloadNow` releases the device before the DLL goes.
- **Choice.** `HeifFile` asks for the GPU for pictures of 2 megapixels or more, and for
  libde265 below that, where starting the GPU takes longer than decoding (embedded
  thumbnails, small pictures). The registry value `HardwareDecoding` (DWORD) under
  `HKLM\SOFTWARE\Parity\HEVC Extension` set to 0 turns GPU decoding off.
- **Result.** The GPU's samples are identical to libde265's on all test pictures and the
  sample photos (`DecodeBench`). On the Intel Iris Xe reference machine full decodes
  (with RGB conversion) take 0.32 instead of 0.56 s for a 37-megapixel grid, and 0.08
  instead of 0.21 s for a 9-megapixel grid.

## Video decoder (ParityHevc.dll)

A synchronous Media Foundation transform (`src/HevcDecoderMft`) that decodes HEVC video
with FFmpeg's decoder (`hevc::StreamDecoder` in Common), with references and B-frame
reordering.

- **Backends:** pictures over one megapixel are decoded on the GPU (Direct3D 11 Video,
  through FFmpeg's hardware acceleration) when the GPU decodes their profile and size
  (4:2:0 Main and Main 10); else, and for small pictures such as HEIF tiles, on the CPU,
  with up to 8 frame threads for large ones. The GPU path takes one thread, since each
  frame thread would need surfaces of its own. `HardwareDecoding=0` (above) turns the
  GPU off.
- **Direct3D 11:** the transform is `MF_SA_D3D11_AWARE`. Given the pipeline's DXGI device
  manager (Media Player, Photos and other Media Engine players), it decodes on that
  device (`GpuOutput`, with the manager's device lock) and copies each picture into a
  texture of Media Foundation's sample allocator, without passing through system memory;
  about 3 times faster to decode and seek. Software-decoded pictures, or a P010 stream
  asked as NV12, are written into the textures from system memory. If the pipeline replaces
  its device (after a driver reset), decoding starts over on the new one.
- **Seeking:** a flush keeps the decoder and its GPU device; decoding restarts from the
  keyframe the source seeks to.
- **Input:** `MFVideoFormat_HEVC`, `HEVC_ES` and `HVCF`, as Annex B byte stream or NAL
  units with 4-byte lengths; parameter sets from `MF_MT_MPEG_SEQUENCE_HEADER` and in-band.
  `HEVC` samples are whole access units. `HEVC_ES` samples are pieces cut anywhere, as
  Windows' MPEG transport stream source (`.ts`, `.m2ts`) delivers them in 8 KB chunks: the
  decoder reassembles access units, and a sample's time goes to the first one starting in it.
- **Output:** NV12 for 8-bit and P010 for 10-bit streams (either can be chosen; the other
  depth is converted), in the pipeline's textures or in system memory, caller-allocated or
  allocated by the decoder.
  Odd sizes are padded to even and the display aperture is set; 4:0:0, 4:2:2 and 4:4:4
  are reduced to 4:2:0. A picture of a new size raises `MF_E_TRANSFORM_STREAM_CHANGE`.
- **Registration:** `MFTRegister` (HKLM) for the video decoder category, and the
  registering user's preferred decoder for `HEVC` and `HVCF` (HKCU), which makes
  Microsoft's HEIF decoder use it (see [limitations.md](limitations.md)). Replaced
  preferences are saved and restored on unregistration.

## Video encoder (ParityHevc.dll)

A synchronous Media Foundation transform (`src/HevcDecoderMft/HevcEncoder`) that encodes
HEVC with x265, written for Windows' HEIF encoder (see [limitations.md](limitations.md)
for how that encoder drives it).

- **Input:** 8-bit NV12, I420/IYUV or YV12 in system memory, even sizes up to 16384; row
  pitch from `IMF2DBuffer2::Lock2DSize`, `IMF2DBuffer` or `MF_MT_DEFAULT_STRIDE`.
- **Output:** Annex B with the parameter sets before every picture (and in
  `MF_MT_MPEG_SEQUENCE_HEADER`), Main profile, every picture intra-coded and output at
  once (no reordering, no latency); the encoder allocates its samples.
- **Settings** (`ICodecAPI`): `AVEncVideoEncodeQP` (constant QP, plus `EncoderQpOffset`,
  5 by default, so that re-saved photos keep about their size), otherwise
  `AVEncCommonQuality` (0 to 100, mapped to x265's CRF), `AVEncCommonQualityVsSpeed`.
  Pictures up to 1 megapixel, such as the HEIF encoder's tiles, use the "ultrafast"
  preset on the calling thread; larger ones "fast" or "medium" with x265's thread pool.
- **Colour:** full range and matrix in the VUI; full-range input is signalled BT.709,
  which is what Windows' HEIF encoder really converts with. Its conversion leaves luma
  from 128 up 1 low (coefficients adding up to 255/256), which the encoder corrects for
  input with that encoder's settings (GOP of 1, quality rate control).
- **Registration:** `MFTRegister` for the video encoder category, and the registering
  user's preferred encoder for output `HEVC` and `HVCF` (`PreferredByOutputType`, HKCU),
  which makes Windows' HEIF encoder use it. Replaced values are restored on
  unregistration.

`tests/Tools/HeifEncodeCheck` saves pictures through Windows' HEIF encoder as the apps do
and compares libheif's decode with the source; `--hook ParityHevc.dll` hands it the
encoder of a build without installing it.

## Lossless rotation (ParityRotate.exe)

Rotation edits metadata only: `RotateLossless` (`src/Common/HeifRotate`) rewrites the
`meta` box so that the primary picture, its thumbnails and its auxiliary pictures (alpha,
depth) get one more quarter turn. Existing `irot` and `imir` associations of those items
are combined with the new turn into a single essential `irot` (and `imir` when the
picture was mirrored), appended after the item's other properties as HEIF requires;
property boxes are reused when identical. `ipma` widens to 15-bit indexes if needed, and
`iloc` offsets of data after `meta` move by the size change. The coded data is copied
unchanged. Files that cannot be updated safely are refused: a `moov` box, a crop (`clap`)
after a transform, data overlapping `meta`, boxes too large for their size fields.

`src/RotateTool` builds `ParityRotate.exe --right|--left|--half <files>`, a windowless
program that reads a file, rotates it, checks that the result opens with the expected
displayed size, writes it to a hidden temporary file in the same folder (flushed to disk)
and swaps it in with `ReplaceFileW`, which keeps the original's attributes, security and
creation time. Errors are shown in a message box and leave the original untouched.

Explorer's "Rotate right" and "Rotate left" (toolbar and menus) are Windows Photo Viewer's
handler (CLSID `{FFE2A43C-56B9-4bf5-9A79-CC6D4285608A}`, verbs `rotate90` and
`rotate270`), which re-encodes the picture. A per-user registration of that class
(`HKCU\Software\Classes\CLSID\…\InprocServer32`, written by `ParityHevc.dll`'s user
registration) puts `ParityHeif.dll` in front of it (`src/WicCodec/ExplorerRotate`):
HEIF files are rotated by `ParityRotate.exe` from the DLL's folder; other files, the
command's state and every other call go to Photo Viewer's handler. Rotations of one
session take turns (a named mutex), so repeated clicks do not collide.

## Registration

`DllRegisterServer` and `DllUnregisterServer` write and remove HKLM entries:

- `CLSID\{ParityHeifDecoder}` with `InprocServer32` (`ThreadingModel=Both`), the WIC
  values (`FriendlyName`, `Author`, `ContainerFormat`, `Formats`, `FileExtensions`,
  `MimeTypes`, `Patterns`) and membership of the WIC decoder category.
- For `.heic`, `.heif` and `.hif`: Windows' photo thumbnail provider under
  `SystemFileAssociations\<ext>\ShellEx`, Windows' photo property handler under
  `PropertySystem\PropertyHandlers\<ext>`, and `PerceivedType=image`. These are written
  only where the value is missing or names a COM class that is no longer registered (an
  uninstalled product's handler, as CopyTrans leaves for `.heif`); another working
  handler is left alone. Explorer's preview pane shows images from their thumbnails.

What these values replaced is saved under `HKLM\SOFTWARE\Parity\HEVC Extension` and
restored on uninstall, but only where the value is still the one the extension wrote.
The setup ([installer/README.md](../installer/README.md)) installs to `%ProgramFiles%\Parity HEVC Extension`
and registers through the same code: `ParityHeif.dll`'s `DllRegisterServer`, and `ParityHevc.dll`'s
`DllInstall` in two parts, `machine` (HKLM, as LocalSystem) and `user` (the preferred decoder and
encoder and the lossless rotate commands in HKCU, for every user through Active Setup). `DllRegisterServer` of `ParityHevc.dll` does
both for the registering user. `tools/Install.ps1` copies the build output and runs `regsvr32`, for
development.

MSIX packaging is not used for the codec: MSIX has no extension point for WIC decoders.
A sparse package could add a Windows 11 context-menu entry later.
