# Common

Static library with all logic that does not depend on COM, so it can be unit-tested:
reading HEIF files from an `IStream` through libheif, pixel conversion, colour handling,
GPU decoding (an HEVC header parser, Direct3D 11 Video and the libheif plugin around them),
security limits and the TraceLogging provider. Implemented from phase 1; see
[docs/architecture.md](../../docs/architecture.md).