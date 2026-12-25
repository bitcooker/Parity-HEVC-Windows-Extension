# HevcDecoderMft

`ParityHevc.dll`: a synchronous Media Foundation HEVC decoder (`IMFTransform`) built on
FFmpeg (GPU or CPU), for video players and for Microsoft's HEIF decoder, which Paint uses, and an
HEVC encoder built on x265, for Windows' HEIF encoder, which Photos, Paint and Photo
Viewer save HEIC with. See
[docs/architecture.md](../../docs/architecture.md) for formats and registration, and
[docs/limitations.md](../../docs/limitations.md) for how Media Foundation finds it.
