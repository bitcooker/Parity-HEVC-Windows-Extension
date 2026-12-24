#Requires -Version 7
<#
.SYNOPSIS
    Lists the WIC decoders for HEIF files, and shows which decoder WIC picks for a file.

.DESCRIPTION
    Asks the Windows Imaging Component itself (IWICImagingFactory::CreateComponentEnumerator), so the
    list is what WIC-based programs in a desktop process see. With -Path, the file is opened through
    IWICImagingFactory::CreateDecoderFromFilename and the chosen decoder is reported.

.EXAMPLE
    tools/Show-WicDecoders.ps1
    tools/Show-WicDecoders.ps1 -All
    tools/Show-WicDecoders.ps1 samples\IMG_0001.HEIC
#>

# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 bitcooker
[CmdletBinding()]
param(
    # A file to open through WIC.
    [Parameter(Position = 0)]
    [string] $Path,

    # List all decoders, not only those for HEIF.
    [switch] $All
)

$ErrorActionPreference = 'Stop'
$parityDecoder = [guid]'01A2A678-39F4-7F68-BF75-934BA23ECA9E'
$containerHeif = [guid]'E1E62521-6787-405B-A339-500715B5763F'

if (-not ('ParityHevc.Tools.Wic' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

namespace ParityHevc.Tools
{
    public sealed class WicDecoder
    {
        public string FriendlyName { get; set; }
        public string Author { get; set; }
        public string Version { get; set; }
        public Guid Clsid { get; set; }
        public Guid ContainerFormat { get; set; }
        public string FileExtensions { get; set; }
        public string MimeTypes { get; set; }
    }

    public sealed class WicOpenResult
    {
        public WicDecoder Decoder { get; set; }
        public int HResult { get; set; }
        public uint FrameCount { get; set; }
        public int FrameHResult { get; set; }
    }

    public static class Wic
    {
        private const uint WICDecoder = 0x1;
        private const uint WICComponentEnumerateRefresh = 0x1;
        private const uint GenericRead = 0x80000000;
        private const int WICDecodeMetadataCacheOnDemand = 0;
        private static readonly Guid ClsidImagingFactory2 = new Guid("317D06E8-5F24-433D-BDF7-79CE68D8ABC2");

        public static List<WicDecoder> GetDecoders()
        {
            var factory = CreateFactory();
            IEnumUnknown enumerator;
            Marshal.ThrowExceptionForHR(factory.CreateComponentEnumerator(WICDecoder, WICComponentEnumerateRefresh, out enumerator));

            var decoders = new List<WicDecoder>();
            object item;
            uint fetched;
            while (enumerator.Next(1, out item, out fetched) == 0 && fetched == 1)
            {
                decoders.Add(Describe((IWICBitmapCodecInfo)item));
            }
            return decoders;
        }

        public static WicOpenResult Open(string path)
        {
            var result = new WicOpenResult();
            IWICBitmapDecoder decoder;
            result.HResult = CreateFactory().CreateDecoderFromFilename(path, IntPtr.Zero, GenericRead, WICDecodeMetadataCacheOnDemand, out decoder);
            if (result.HResult < 0)
            {
                return result;
            }

            object info;
            if (decoder.GetDecoderInfo(out info) >= 0)
            {
                result.Decoder = Describe((IWICBitmapCodecInfo)info);
            }

            uint count;
            result.FrameHResult = decoder.GetFrameCount(out count);
            result.FrameCount = count;
            if (result.FrameHResult >= 0 && count > 0)
            {
                object frame;
                result.FrameHResult = decoder.GetFrame(0, out frame);
            }
            return result;
        }

        private static IWICImagingFactory CreateFactory()
        {
            return (IWICImagingFactory)Activator.CreateInstance(Type.GetTypeFromCLSID(ClsidImagingFactory2, true));
        }

        private delegate int StringGetter(uint count, StringBuilder buffer, out uint actual);

        private static string GetString(StringGetter getter)
        {
            uint length;
            if (getter(0, null, out length) < 0 || length == 0)
            {
                return string.Empty;
            }
            var buffer = new StringBuilder((int)length);
            return getter(length, buffer, out length) < 0 ? string.Empty : buffer.ToString();
        }

        private static WicDecoder Describe(IWICBitmapCodecInfo info)
        {
            Guid clsid, container;
            info.GetCLSID(out clsid);
            info.GetContainerFormat(out container);
            return new WicDecoder
            {
                FriendlyName = GetString(info.GetFriendlyName),
                Author = GetString(info.GetAuthor),
                Version = GetString(info.GetVersion),
                Clsid = clsid,
                ContainerFormat = container,
                FileExtensions = GetString(info.GetFileExtensions),
                MimeTypes = GetString(info.GetMimeTypes),
            };
        }
    }

    [ComImport, Guid("ec5ec8a9-c395-4314-9c77-54d7a935ff70"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    internal interface IWICImagingFactory
    {
        [PreserveSig] int CreateDecoderFromFilename([MarshalAs(UnmanagedType.LPWStr)] string fileName, IntPtr vendor, uint desiredAccess, int metadataOptions, out IWICBitmapDecoder decoder);
        // Slots that are not called; only their position in the vtable matters.
        void CreateDecoderFromStream();
        void CreateDecoderFromFileHandle();
        void CreateComponentInfo();
        void CreateDecoder();
        void CreateEncoder();
        void CreatePalette();
        void CreateFormatConverter();
        void CreateBitmapScaler();
        void CreateBitmapClipper();
        void CreateBitmapFlipRotator();
        void CreateStream();
        void CreateColorContext();
        void CreateColorTransformer();
        void CreateBitmap();
        void CreateBitmapFromSource();
        void CreateBitmapFromSourceRect();
        void CreateBitmapFromMemory();
        void CreateBitmapFromHBITMAP();
        void CreateBitmapFromHICON();
        [PreserveSig] int CreateComponentEnumerator(uint componentTypes, uint options, out IEnumUnknown enumerator);
    }

    [ComImport, Guid("00000100-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    internal interface IEnumUnknown
    {
        [PreserveSig] int Next(uint count, [MarshalAs(UnmanagedType.IUnknown)] out object element, out uint fetched);
        [PreserveSig] int Skip(uint count);
        [PreserveSig] int Reset();
        [PreserveSig] int Clone(out IEnumUnknown enumerator);
    }

    [ComImport, Guid("9edde9e7-8dee-47ea-99df-e6faf2ed44bf"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    internal interface IWICBitmapDecoder
    {
        void QueryCapability();
        void Initialize();
        [PreserveSig] int GetContainerFormat(out Guid format);
        [PreserveSig] int GetDecoderInfo([MarshalAs(UnmanagedType.IUnknown)] out object info);
        void CopyPalette();
        void GetMetadataQueryReader();
        void GetPreview();
        void GetColorContexts();
        void GetThumbnail();
        [PreserveSig] int GetFrameCount(out uint count);
        [PreserveSig] int GetFrame(uint index, [MarshalAs(UnmanagedType.IUnknown)] out object frame);
    }

    [ComImport, Guid("e87a44c4-b76e-4c47-8b09-298eb12a2714"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    internal interface IWICBitmapCodecInfo
    {
        // IWICComponentInfo
        [PreserveSig] int GetComponentType(out int type);
        [PreserveSig] int GetCLSID(out Guid clsid);
        [PreserveSig] int GetSigningStatus(out uint status);
        [PreserveSig] int GetAuthor(uint count, [MarshalAs(UnmanagedType.LPWStr)] StringBuilder buffer, out uint actual);
        [PreserveSig] int GetVendorGUID(out Guid vendor);
        [PreserveSig] int GetVersion(uint count, [MarshalAs(UnmanagedType.LPWStr)] StringBuilder buffer, out uint actual);
        [PreserveSig] int GetSpecVersion(uint count, [MarshalAs(UnmanagedType.LPWStr)] StringBuilder buffer, out uint actual);
        [PreserveSig] int GetFriendlyName(uint count, [MarshalAs(UnmanagedType.LPWStr)] StringBuilder buffer, out uint actual);
        // IWICBitmapCodecInfo
        [PreserveSig] int GetContainerFormat(out Guid format);
        [PreserveSig] int GetPixelFormats(uint count, IntPtr formats, out uint actual);
        [PreserveSig] int GetColorManagementVersion(uint count, [MarshalAs(UnmanagedType.LPWStr)] StringBuilder buffer, out uint actual);
        [PreserveSig] int GetDeviceManufacturer(uint count, [MarshalAs(UnmanagedType.LPWStr)] StringBuilder buffer, out uint actual);
        [PreserveSig] int GetDeviceModels(uint count, [MarshalAs(UnmanagedType.LPWStr)] StringBuilder buffer, out uint actual);
        [PreserveSig] int GetMimeTypes(uint count, [MarshalAs(UnmanagedType.LPWStr)] StringBuilder buffer, out uint actual);
        [PreserveSig] int GetFileExtensions(uint count, [MarshalAs(UnmanagedType.LPWStr)] StringBuilder buffer, out uint actual);
    }
}
'@
}

function Get-ServerPath([guid] $Clsid) {
    $key = "Registry::HKEY_CLASSES_ROOT\CLSID\{$Clsid}\InprocServer32"
    if (Test-Path $key) { (Get-Item $key).GetValue('') } else { '' }
}

function Format-Decoder($Decoder) {
    [pscustomobject]@{
        FriendlyName   = $Decoder.FriendlyName
        Author         = $Decoder.Author
        Version        = $Decoder.Version
        IsParity       = $Decoder.Clsid -eq $parityDecoder
        Clsid          = $Decoder.Clsid.ToString('B').ToUpperInvariant()
        Container      = if ($Decoder.ContainerFormat -eq $containerHeif) { 'HEIF' } else { $Decoder.ContainerFormat.ToString('B').ToUpperInvariant() }
        FileExtensions = $Decoder.FileExtensions
        Server         = Get-ServerPath $Decoder.Clsid
    }
}

$decoders = [ParityHevc.Tools.Wic]::GetDecoders()
if (-not $All) {
    $decoders = $decoders | Where-Object {
        $_.ContainerFormat -eq $containerHeif -or $_.FileExtensions -match '\.(heic|heif|hif)\b'
    }
}
$decoders | ForEach-Object { Format-Decoder $_ } | Format-Table -AutoSize -Wrap FriendlyName, Author, Version, IsParity, Clsid, Container, FileExtensions, Server

if ($Path) {
    $fullPath = (Resolve-Path -LiteralPath $Path).ProviderPath
    $result = [ParityHevc.Tools.Wic]::Open($fullPath)
    Write-Host "File: $fullPath"
    if ($result.HResult -lt 0) {
        Write-Host ('WIC found no decoder that opens it: 0x{0:X8}' -f $result.HResult)
    }
    else {
        $decoder = Format-Decoder $result.Decoder
        Write-Host "Decoder: $($decoder.FriendlyName) $($decoder.Clsid)$(if ($decoder.IsParity) { ' (Parity)' })"
        Write-Host ('Frames: {0}, first frame: 0x{1:X8}' -f $result.FrameCount, $result.FrameHResult)
    }
}
