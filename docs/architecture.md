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
| Photos app | Uses WIC; behaviour with two HEIF decoders installed is unknown (phase 4) | Maybe |
| Video apps | A Media Foundation HEVC decoder (`IMFTransform`) | Optional, phase 8 |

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
    hevc["HEVC backends:<br/>libde265 (software)<br/>Direct3D 11 Video (GPU, phase 6)"]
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
3. **Size and format.** `GetSize` reports the displayed size, after rotation and
   cropping. `GetPixelFormat` reports `GUID_WICPixelFormat32bppBGR` for 8-bit pictures;
   `32bppBGRA` with alpha and 64-bit RGBA formats for 10-bit pictures follow in phase 5.
4. **Pixels.** `CopyPixels` decodes on first use and caches the result in the decoder,
   shared by its frames; later calls copy the requested rectangle. libheif decodes grid
   tiles in parallel and converts YCbCr to RGB using the picture's matrix coefficients.
5. **Orientation.** HEIF transformations are part of the picture and are always applied.
   The EXIF orientation exposed through metadata is reported as 1 (upright), so viewers
   do not rotate a second time.
6. **Colour.** An ICC profile is returned through `GetColorContexts`, and the pixels are
   left as they are. Without one, nclx colour information with primaries other than
   BT.709 (Display P3, BT.2020) is converted to sRGB while decoding (`GamutConverter`:
   linearise, 3 x 3 matrix with Bradford white-point adaptation, clip, sRGB encode).
   libheif itself does not convert primaries.
7. **Fast path.** `IWICBitmapSourceTransform::CopyPixels` with a smaller size uses the
   HEIF thumbnail when it is large enough, otherwise decodes and scales. Explorer
   thumbnails use this.

## Threading and lifetime

- Registered with `ThreadingModel=Both`. Objects are free-threaded and guard their state
  with a lock, because WIC may call them from several threads.
- The DLL counts live objects and implements `DllCanUnloadNow`, so hosts can unload it.
- No global state except libheif initialisation (once per process) and the TraceLogging
  provider.

## Hardware decoding (phase 6)

Direct3D 11 Video (DXVA) is the vendor-neutral, Microsoft-recommended way to use a GPU's
fixed-function HEVC decoder (`D3D11_DECODER_PROFILE_HEVC_VLD_MAIN`/`MAIN10`). It needs
our own HEVC header parsing to fill the DXVA picture parameters, which is why it comes
after the software path. The backend is chosen per picture; any failure falls back to
libde265.

## Registration

`DllRegisterServer` and `DllUnregisterServer` write and remove HKLM entries:

- `CLSID\{ParityHeifDecoder}` with `InprocServer32` (`ThreadingModel=Both`), the WIC
  values (`FriendlyName`, `Author`, `ContainerFormat`, `Formats`, `FileExtensions`,
  `MimeTypes`, `Patterns`) and membership of the WIC decoder category.
- `SystemFileAssociations\.heic`, `.heif` and `.hif`: thumbnail and property handlers
  pointing at Windows' built-in handlers, only where none are registered.

Values that existed before are saved under the extension's own key and restored on
uninstall. `tools/Install.ps1` copies the DLL to `%ProgramFiles%\Parity HEVC Extension`
and registers it with `regsvr32`.

MSIX packaging is not used for the codec: MSIX has no extension point for WIC decoders.
A sparse package could add a Windows 11 context-menu entry later.
