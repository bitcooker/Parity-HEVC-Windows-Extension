# Limitations, open questions and risks

## Open questions

| Question | Why it matters | Answered in |
|---|---|---|
| Does the modern Photos app use a third-party WIC decoder for HEIC while Microsoft's HEIF Image Extension is installed? | Photos is the default viewer. Third-party WIC decoders are reported to work in Photos for formats Microsoft does not decode itself; for HEIC, Microsoft's own decoder competes. The CopyTrans HEIC extension does not reach Photos on the reference machine. | Phase 4 |
| Which decoder does WIC choose when two match a file? | Decides whether Explorer and other apps use ours or Microsoft's failing one. | Phases 2 and 4 |
| Can a desktop-registered Media Foundation decoder serve packaged apps? | Decides whether phase 8 can help the Photos app. | Phase 4 |

## Known limitations

- **Read-only.** No HEIC encoding through WIC; Parity converts. Until phase 9, viewers
  cannot save a rotation either: Photo Viewer reports that the rotation could not be
  saved, and the file is left unchanged.
- **x64 only.** 32-bit programs and ARM64 Windows are not served.
- **HEVC only.** AVIF and other HEIF codecs are not included (Windows' AV1 extension
  handles AVIF).
- **No HDR display.** HDR pictures (PQ, HLG, gain maps) are shown tone-mapped to SDR;
  Windows' HDR photo pipeline is not reachable from a WIC decoder.
- **Depth maps, gain maps and portrait mattes** are not exposed.
- **Live Photos and Motion Photos** show the still picture only.
- **CPU decoding until phase 6.** GPU decoding is optional and comes late.
- **Not distributable.** See [legal.md](legal.md).

Until phase 5:

- Pictures are delivered as 8-bit `32bppBGR`: 10-bit pictures are reduced to 8 bits and
  an alpha channel is ignored.
- PQ and HLG pictures are not tone-mapped, so they look flat.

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
  Both features are implemented in phase 3. Pattern position and container format GUID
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
