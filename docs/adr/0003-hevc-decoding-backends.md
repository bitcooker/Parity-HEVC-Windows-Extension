# 0003: libde265 first, Direct3D 11 Video later

Status: Accepted

## Context

HEIC pictures are HEVC-coded. They can be decoded on the CPU by a software decoder, or
by the GPU's fixed-function decoder. The reference machine's Intel Iris Xe supports HEVC
Main and Main 10 decoding.

## Decision

1. **libde265** through libheif as the first, always-available backend. It is the decoder
   libheif is built and tested with, and Parity already verifies its output against it.
2. **Direct3D 11 Video (DXVA)** as an optional GPU backend in phase 6. It is
   vendor-neutral (Intel, NVIDIA, AMD) and the Microsoft-recommended path to hardware
   decoding when Media Foundation's HEVC decoder (the missing paid component) is absent.
3. The backend is chosen per picture, with automatic fallback to libde265.

## Alternatives considered

- *FFmpeg:* what CopyTrans ships; larger, with no advantage over libde265 for still
  pictures.
- *Media Foundation's HEVC decoder:* unavailable without the paid extension.
- *Vendor SDKs (Intel oneVPL, NVIDIA NVDEC, AMD AMF):* one implementation per vendor;
  Direct3D 11 Video covers all of them.

## Consequences

- The software path works everywhere from phase 2.
- The GPU backend needs an HEVC header parser and careful validation against libde265.
- Implemented in phase 6 as a libheif decoder plugin, so libheif's grid, alpha and colour
  handling stay shared by both backends.
