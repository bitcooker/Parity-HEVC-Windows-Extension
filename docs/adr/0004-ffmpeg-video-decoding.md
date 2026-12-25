# 0004: FFmpeg for video decoding

Status: Accepted

## Context

`ParityHevc.dll` decoded video with libde265 on up to 4 threads: about 50 frames per second
for 1080p, so that seeking, which decodes every frame from the previous keyframe (8 s apart
in phone videos), took up to 5 s. libde265 has no frame-level threading, and without
Microsoft's paid extension no other HEVC decoder is on the machine.

## Decision

Video is decoded with **FFmpeg**'s HEVC decoder from vcpkg's standard package (feature
`avcodec` only), on the GPU through its Direct3D 11 hardware acceleration, else on the CPU
with frame threads. Photos keep libde265 and the Direct3D 11 backend of
[0003](0003-hevc-decoding-backends.md).

## Alternatives considered

- *libde265 with more threads and less copying:* about 90 frames per second at best.
- *Our own reference handling on the existing Direct3D 11 path:* a large, error-prone
  decoder to maintain.
- *A vcpkg overlay port building only the HEVC decoder:* a smaller DLL, but a copy of
  vcpkg's port to update by hand, which could silently keep an old FFmpeg.

## Consequences

- 1080p decodes at about 250 frames per second on an Intel Iris Xe; seeks take about 1 s.
- `ParityHevc.dll` grows by about 13 MB: the standard package links all of FFmpeg's
  decoders. Updates arrive with the vcpkg baseline.
- FFmpeg takes about 15 minutes to build the first time.
