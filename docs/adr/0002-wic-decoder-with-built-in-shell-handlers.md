# 0002: A WIC decoder, reusing Windows' thumbnail and property handlers

Status: Accepted

## Context

Windows needs three things to treat HEIC like JPEG: pixels for viewers, thumbnails in
Explorer, and properties (date taken, camera, GPS) for Explorer's details and search.
The CopyTrans HEIC extension, inspected on the reference machine, registers a WIC
decoder that is also its property handler, and points `.heic` at Windows' own photo
thumbnail provider.

## Decision

- Implement one WIC decoder (`IWICBitmapDecoder`, `IWICBitmapFrameDecode`,
  `IWICBitmapSourceTransform`, `IWICMetadataBlockReader`).
- Register Windows' photo thumbnail provider and photo property handler for `.heic`,
  `.heif` and `.hif`. Both work through WIC, so they work as soon as the decoder and
  its metadata do.
- Write our own `IThumbnailProvider` or `IPropertyStore` only if phase 3 shows the
  built-in handlers are too slow or miss data.

## Alternatives considered

- *Own thumbnail and property handlers from the start:* more of our code inside
  Explorer, duplicating what Windows already does.
- *Only a Media Foundation HEVC decoder,* letting Microsoft's HEIF extension do the
  rest: fixes video too, but its effect on packaged apps is unknown; kept as phase 8.

## Consequences

- Explorer integration needs only registration entries.
- The quality of the WIC metadata implementation decides what Explorer shows.
