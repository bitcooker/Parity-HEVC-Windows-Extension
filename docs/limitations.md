# Limitations, open questions and risks

## Open questions

| Question | Why it matters | Status |
|---|---|---|
| Does the modern Photos app use a third-party WIC decoder for HEIC while Microsoft's HEIF Image Extension is installed? | Photos is the default viewer. | **Answered in phase 4: yes.** See findings. |
| Which decoder does WIC choose when two match a file? | Decides whether Explorer and other apps use ours or Microsoft's failing one. | **Answered in phases 2 and 4.** See findings. |
| Can a desktop-registered Media Foundation decoder serve packaged apps? | Paint decodes HEIC only with Microsoft's HEIF decoder, which needs an HEVC decoder in Media Foundation. | **Answered in phase 8: yes**, with a per-user preference. See findings. |

## How apps choose a HEIC decoder (phase 4)

Measured on the reference machine with Microsoft's HEIF Image Extension 1.2.70 installed
and the HEVC Video Extensions not installed. A decoder is chosen in one of three ways:

| Way | Used by | Result |
|---|---|---|
| WIC arbitration (`CreateDecoderFromFilename`/`FromStream`): every decoder whose pattern matches is asked `QueryCapability`; the one reporting the most capabilities wins | Explorer (thumbnails, properties), Photo Viewer, **Photos app**, most desktop programs | **Parity's decoder** |
| WinRT `BitmapDecoder.CreateAsync(stream)`: also asks our decoder, then calls `GetContainerFormat` and, for the HEIF container, switches to Windows' built-in HEIF decoder | WinRT and UWP apps that use the generic call | Microsoft's decoder (fails) |
| Explicit: `CreateDecoder(GUID_ContainerFormatHeif)` with any vendor, or WinRT `BitmapDecoder.HeifDecoderId` | **Paint** (for the pixels; it reads size and metadata through ours) | Microsoft's decoder (fails) |

Built-in decoders are created inside WIC, not through COM, so registering our DLL under
Microsoft's decoder CLSID (tested per user) has no effect. `Vendor` values
(Microsoft, Microsoft built-in) and `ArbitrationPriority` make no difference either.

Reporting a container format GUID of our own instead of `GUID_ContainerFormatHeif`
(what CopyTrans does) makes WinRT's generic call keep our decoder; Paint still fails.
It was not adopted: Explorer's metadata policies and apps that check for the HEIF
container rely on the standard GUID, and Photos works without it.

Consequences for the plan:

- **Photos works** with the extension as it is: full-resolution pixels, metadata and the
  colour profile come from our decoder (traced with an instrumented build). Phase 10
  later made Photos use Microsoft's decoder instead, so that edits keep EXIF (see
  "Metadata on saving").
- **Paint** can only work through Microsoft's HEIF decoder, which needs an HEVC decoder
  in Media Foundation: phase 8. Whether a desktop-registered MFT reaches packaged Paint
  is phase 8's first question.
- WinRT apps that use `BitmapDecoder.CreateAsync(stream)` behave like Paint.

## How Media Foundation picks an HEVC decoder (phase 8)

Traced with a logging stub decoder and by intercepting `MFTEnumEx` in a process that runs
Microsoft's HEIF decoder:

- Media Foundation reads decoder registrations from HKLM only, and leaves out entries
  that differ from what `MFTRegister` writes: an explicit `MFTFlags` value of 0 was
  enough to hide one. So the decoder is registered with `MFTRegister`.
- Video players find it without further steps: Windows' Media Player app (through its
  playback host process) and desktop players such as PotPlayer created and configured it.
- Microsoft's HEIF decoder enumerates with `MFT_ENUM_FLAG_SYNCMFT |
  MFT_ENUM_FLAG_SORTANDFILTER_APPROVED_ONLY` for the subtypes `HEVC` and `HVCF`.
  "Approved" admits Windows' and Microsoft Store codecs, third-party decoders with a merit
  certified by Microsoft, and decoders on Media Foundation's preferred list. The
  machine-wide preferred list (HKLM) is writable only by TrustedInstaller; the per-user
  one, `HKCU\Software\Classes\MediaFoundation\Transforms\Preferred`, is honoured too. With
  our decoder preferred there for `HEVC` and `HVCF`, Microsoft's HEIF decoder uses it,
  also inside Paint.
- Microsoft's HEIF decoder passes the parameter sets in `MF_MT_MPEG_SEQUENCE_HEADER`
  (Annex B), one sample per tile with start codes, then drains.

## How Windows' HEIF encoder uses an HEVC encoder (phase 10)

Traced with `HeifEncodeCheck --hook` and a logging build of the encoder:

- It enumerates `MFT_CATEGORY_VIDEO_ENCODER` with `MFT_ENUM_FLAG_SYNCMFT |
  MFT_ENUM_FLAG_SORTANDFILTER_APPROVED_ONLY` for output `HEVC` (and `HVCF`); the encoder
  is preferred for the user under `HKCU\...\Transforms\PreferredByOutputType`, as the
  decoder is under `Preferred`.
- It splits the picture into 512 x 512 tiles (smaller pictures are one tile) and encodes
  them on six encoder instances at once: NV12, full range, row pitch possibly wider than
  the picture. Each encoder therefore runs x265 on the calling thread, with its fastest
  preset.
- Settings through `ICodecAPI`: GOP size 1, rate control "quality" and a constant QP
  derived from the WIC `ImageQuality` option (15 by default, 5 at 1.0, 25 at 0.5). QP 15
  is finer than phone cameras encode: re-saving a photo, as rotating in Photo Viewer does,
  made iPhone photos 36 % and Samsung photos 57 % larger, spending the bits on the
  original's compression noise. The encoder therefore codes 5 steps coarser (QP 20 by
  default: 94 % and 112 % of the original size, 44 to 46 dB PSNR; saving again adds
  almost no further loss). `EncoderQpOffset` (DWORD, may be negative) under
  `HKCU\Software\Parity\HEVC Extension` (or HKLM) changes the offset; 0 codes the
  requested QP.
- Its input type says BT.601, but it converts RGB with BT.709 coefficients: decoded as
  BT.601 the result had 38 dB PSNR, as BT.709 51 dB. The encoder signals BT.709 for
  full-range input. Windows then writes a matching `colr` box.
- Its conversion's integer coefficients add up to 255/256, so grey 129 to 255 come out 1
  low. Unchecked, every save darkened a photo by about 0.35 levels (-2.8 after 8 saves, 35
  dB PSNR); the encoder adds the 1 back (0.1 levels and 37 dB after 8 saves).
- A WIC encoder of our own cannot take over HEIF saving: WIC lists Microsoft's packaged
  HEIF encoder before every registered one (HKCU and HKLM alike), and
  `CreateEncoder(GUID_ContainerFormatHeif)` takes the first. So rotating in Photo Viewer
  or Photos stays a re-encode; rotating in Explorer is the lossless way.
- Apps that were running before installation, such as Photos in the background, keep
  failing (0-byte files) until restarted.
- **Metadata on saving.** Windows' HEIF encoder copies EXIF and XMP only from
  Microsoft's own HEIF decoder, through a private interface
  (`{A27CAE65-8BBB-4EB3-B75B-769BA7795FEA}`, defined only in the HEIF extension's
  `msheif_store.dll`). Traced in Photos with an instrumented decoder: when Photos rotated
  a photo read through our decoder, the encoder read the metadata blocks, asked for that
  interface and copied nothing (the saved file had no date, camera or exposure); through
  Microsoft's decoder the same rotation kept all of it. Copies through the documented
  routes fail with either decoder: `IWICMetadataBlockWriter::InitializeFromBlockReader`
  and query-writer copies of whole blocks write nothing, and WinRT
  `BitmapProperties.SetPropertiesAsync` keeps only the camera model. So in Photos our WIC
  decoder steps aside (`DllGetClassObject` refuses the class, and WIC takes Microsoft's
  decoder, which decodes through our video decoder): photos open more slowly there, as in
  Paint, but keep their metadata when edited. The REG_MULTI_SZ value
  `MicrosoftDecoderApps` under `HKCU` (or HKLM) `\Software\Parity\HEVC Extension` lists
  the programs (default `Photos.exe`; empty turns it off). Paint keeps metadata anyway,
  since it always reads through Microsoft's decoder. `HeifEncodeCheck --decoder
  parity|microsoft --copy block|query|leaves|winrt` repeats these copies.

## Known limitations

- **Microsoft's HEIF decoder and encoder use ours only for users who have the preferred-transform
  entries** (per user, in HKCU). The setup gives them to every user at sign-in (Active Setup);
  `tools/Install.ps1` only to the user running it. Other users of a script installation can run
  `regsvr32 /n /i:user "%ProgramFiles%\Parity HEVC Extension\ParityHevc.dll"` (no administrator
  needed).
- **Video is decoded on the GPU** only for 4:2:0 Main and Main 10 streams that the GPU
  takes; others (4:2:2, 4:4:4, 12-bit, or no usable GPU) are decoded on the CPU. Players
  that give the decoder their Direct3D 11 device (Media Player, Photos) keep frames on
  the GPU: on an Intel Iris Xe, 1080p decodes at about 1000 frames per second and 4K
  10-bit at 200, and a seek, which decodes every frame from the previous keyframe (8 s
  apart in phone videos), takes about 0.3 s for 1080p and 1.3 s for 4K. Without it, frames
  are copied to system memory (about 280 and 70 frames per second).
- **Dolby Vision is shown without its enhancements:** only the base layer is decoded; the
  metadata (RPU) and enhancement layer are ignored. Profiles whose base layer plays on its
  own (such as 4, 7 and 8) look right, in SDR or HDR10 as the base layer is; profile 5,
  which has no such base layer, shows wrong colours (purple and green).
- **Some Samsung crops are not shown:** a file whose declared size (`ispe`) is the coded
  size before the video's own cropping (such as 1848 x 1896 declared for 1848 x 1892
  decoded) is refused by libheif ("Decoded image does not have the size signaled"), so
  viewing it through the extension fails; Microsoft's decoder accepts it.
- **Paint is slower than the other viewers,** and so is Photos, which reads HEIC through
  Microsoft's decoder to keep metadata when saving (see findings): Microsoft's HEIF
  decoder sends a grid's tiles to the video decoder one at a time, so a 12-megapixel
  iPhone photo takes about 2 s there against 0.1 s through our WIC decoder. Using the GPU
  for those single intra tiles would help.
- **Saving HEIC from Windows apps re-encodes the picture** (Photos and Paint "Save as",
  rotating in Photos and Photo Viewer): Windows' HEIF encoder decodes, converts and
  encodes again through our x265 encoder (phase 10), losing a little quality each time
  (about 44 to 46 dB PSNR at the default setting, at about the original size). Rotating
  in Explorer is lossless (phase 9). Like decoding in Paint, saving needs the per-user
  preferred-transform entries (above).
- **Explorer's rotate commands are taken over per user,** and uninstalling restores them for
  the users signed in at that moment. A user who was not signed in keeps an entry naming the
  removed DLL, and their "Rotate right/left" fail until the extension is installed again or
  the key `HKCU\Software\Classes\CLSID\{FFE2A43C-56B9-4bf5-9A79-CC6D4285608A}` is deleted.
- **x64 only.** 32-bit programs and ARM64 Windows are not served.
- **HEVC only.** AVIF and other HEIF codecs are not included (Windows' AV1 extension
  handles AVIF).
- **No HDR display.** HDR pictures (PQ, HLG) are shown tone-mapped to SDR; Windows' HDR
  photo pipeline is not reachable from a WIC decoder. Gain maps (Apple, Ultra HDR) are
  ignored: the SDR base picture is shown.
- **Tone mapping** follows BT.2408 (reference white 203 cd/m2 becomes SDR white) and the
  BT.2390 curve, per colour channel, so very bright saturated colours can shift slightly
  in hue. PQ content is assumed to peak at its MaxCLL, or 1000 cd/m2 when the file does
  not say; HLG is shown as on a 1000 cd/m2 display, with the system gamma applied per
  channel.
- **Depth maps, gain maps and portrait mattes** are not exposed.
- **Live Photos and Motion Photos** show the still picture only.
- **GPU decoding** covers 4:2:0 pictures with 8 or 10 bits, which is what phones and
  cameras write. 4:4:4, 4:2:2, alpha planes, range extensions and pictures below 2
  megapixels are decoded on the CPU. A hostile file reaches the GPU's decoder only after
  its parameter sets pass validation, but the slice data itself is the GPU driver's to
  handle; set `HardwareDecoding` to 0 (see [architecture.md](architecture.md)) to keep
  everything on the CPU.
- **Not published.** The code is GPL-3.0-or-later, but HEVC patents restrict distribution; the repository is private. See [legal.md](legal.md).
- **Memory exhaustion.** When memory runs out, decodes fail with `E_OUTOFMEMORY` and the
  host keeps running. At the very edge, when not even a thread's stack can grow, Windows
  ends the process with a stack overflow; that affects every program and cannot be
  handled. GPU decoding is skipped with less than about 512 MB of headroom, because the
  graphics driver may end the process when it runs out of memory itself.


Behaviour worth knowing:

- **Truncated files** decode as far as their data goes, with the rest filled in, as
  viewers do with truncated JPEGs. Files cut off before the picture data are rejected.
- **Colour.** An embedded ICC profile is passed to WIC untouched; applications that
  colour-manage (Photo Viewer, Photos) apply it. Pictures described only by nclx colour
  information with wide-gamut primaries (Display P3, BT.2020) are converted to sRGB
  while decoding. BT.709-family transfer curves are shown like sRGB, as other viewers do.
- **Thumbnails** made without an embedded HEIF thumbnail are scaled in YCbCr before the
  conversion to RGB. They match a scaled full decode except at sharp edges between
  saturated colours, where they may differ slightly.

## Findings

- **Phase 2, decoder choice.** With our decoder installed (HKLM), WIC still chose the
  CopyTrans HEIC decoder for every test file, and CopyTrans failed on all small ones
  (`E_FAIL`). With CopyTrans uninstalled, WIC chose Microsoft's HEIF decoder, which
  fails with `0xC00D5212` (no HEVC decoder in Media Foundation). `ArbitrationPriority`
  cannot help: 0 is both the default and the best value.

  What decides is `QueryCapability`: WIC asks every matching decoder and prefers the one
  reporting more capabilities. Microsoft's decoder reports `0x1A` (all images, metadata,
  thumbnail); ours reported `0x6` (all and some images) and lost. Reporting metadata and
  thumbnail support as well (`0x1E`) makes WIC choose ours, verified with a test build.
  Both features are implemented. Pattern position and container format GUID
  made no difference. Whether ours also wins against CopyTrans was not tested.
- **Phase 2, Paint.** The Windows 11 Paint app (packaged) uses our decoder through WIC
  for size, format and metadata (traced: it queries about 100 `System.*` properties and
  gives up if `GetMetadataQueryReader` fails), but never calls `CopyPixels` on it. It
  loads Media Foundation, so it most likely decodes the pixels with Microsoft's HEIF
  decoder by its CLSID (as `Windows.Graphics.Imaging.BitmapDecoder.HeifDecoderId` does),
  which bypasses WIC's decoder choice. The canvas stays white. This is the same question
  as for the Photos app and moves to phase 4. The classic Photo Viewer works.
- **Phase 3, metadata layout.** Microsoft's HEIF decoder exposes EXIF as an IFD block,
  XMP as an XMP block, a HEIF properties block (`/heifProps/Orientation`) and, for some
  files, an HDR block. Ours exposes the first two, which is all WIC's photo metadata
  policy needs for Explorer's Details: date taken, camera, exposure and ISO resolve, and
  `System.Photo.Orientation` is not found, which viewers treat as upright. Microsoft's
  query reader crashes its process when enumerating `/heifProps` (seen in
  WicDecodeCheck, also without our decoder loaded). GPS could not be checked: none of
  the sample photos has GPS data.
- **Phase 3, speed** (reference machine, i7-1165G7). Full decodes: 37-megapixel Samsung
  pictures coded as one HEVC image 0.7 to 0.9 s (2.1 s before using libde265's threads),
  12-megapixel iPhone grids about 0.16 s. Thumbnails: 15 to 40 ms from an embedded HEIF
  thumbnail; about 0.14 s for a 12-megapixel grid without one (YCbCr-domain scaling);
  about 0.7 s for the 37-megapixel single pictures, which have no embedded thumbnail.

## Risks

| Risk | Impact | Mitigation |
|---|---|---|
| A crash or hang in the codec takes down Explorer or a viewer | High | No exceptions across COM, limits, fuzzing, verifier runs; Explorer extracts thumbnails in an isolated process by default |
| Hostile or corrupt files | High | libheif security limits, bounds checks, fuzzing |
| Windows updates change how Photos picks decoders | Medium | Phase 4 documents the mechanism; re-check after feature updates |
| Conflicts with Microsoft's HEIF extension or CopyTrans HEIC | Medium | Save and restore registrations; test install and uninstall with both present |
| Static LGPL linking | None for personal use | Switch to DLLs before any distribution |
