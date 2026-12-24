# Limitations, open questions and risks

## Open questions

| Question | Why it matters | Answered in |
|---|---|---|
| Does the modern Photos app use a third-party WIC decoder for HEIC while Microsoft's HEIF Image Extension is installed? | Photos is the default viewer. Third-party WIC decoders are reported to work in Photos for formats Microsoft does not decode itself; for HEIC, Microsoft's own decoder competes. The CopyTrans HEIC extension does not reach Photos on the reference machine. | Phase 4 |
| Which decoder does WIC choose when two match a file? | Decides whether Explorer and other apps use ours or Microsoft's failing one. | Phases 2 and 4 |
| Can a desktop-registered Media Foundation decoder serve packaged apps? | Decides whether phase 8 can help the Photos app. | Phase 4 |

## Known limitations

- **Read-only.** No HEIC encoding through WIC; Parity converts.
- **x64 only.** 32-bit programs and ARM64 Windows are not served.
- **HEVC only.** AVIF and other HEIF codecs are not included (Windows' AV1 extension
  handles AVIF).
- **No HDR display.** HDR pictures (PQ, HLG, gain maps) are shown tone-mapped to SDR;
  Windows' HDR photo pipeline is not reachable from a WIC decoder.
- **Depth maps, gain maps and portrait mattes** are not exposed.
- **Live Photos and Motion Photos** show the still picture only.
- **CPU decoding until phase 6.** GPU decoding is optional and comes late.
- **Not distributable.** See [legal.md](legal.md).

## Risks

| Risk | Impact | Mitigation |
|---|---|---|
| A crash or hang in the codec takes down Explorer or a viewer | High | No exceptions across COM, limits, fuzzing, verifier runs; Explorer extracts thumbnails in an isolated process by default |
| Hostile or corrupt files | High | libheif security limits, bounds checks, fuzzing |
| Windows updates change how Photos picks decoders | Medium | Phase 4 documents the mechanism; re-check after feature updates |
| Conflicts with Microsoft's HEIF extension or CopyTrans HEIC | Medium | Save and restore registrations; test install and uninstall with both present |
| Static LGPL linking | None for personal use | Switch to DLLs before any distribution |
