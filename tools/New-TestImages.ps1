#Requires -Version 7
<#
.SYNOPSIS
    Regenerates the HEIC test images in tests/data.

.DESCRIPTION
    Draws test pictures with ImageMagick, saves them as JPEG (with EXIF orientation or an embedded ICC
    profile where needed) and converts them to HEIC with Parity, which stores EXIF orientation as HEIF
    rotation and mirroring, copies ICC profiles byte for byte, and writes pictures above 8.9 megapixels
    as grids. The outputs are committed, so this script is only needed to change them.

    Pictures Parity cannot make (10-bit, HDR, alpha, several pictures) are written as raw HEVC by
    FFmpeg's x265 encoder, losslessly, and wrapped into HEIF by HeifMux (tests/Tools/HeifMux).

    Every picture shows four quadrants, as displayed: red top left, green top right, blue bottom left,
    light grey bottom right. Tests check the quadrant colours, which reveals wrong rotation, mirroring,
    channel order and cropping. The HDR pictures show grey levels and red instead (see tests/data).

.PARAMETER Parity
    Path of parity.exe. Defaults to a build in the sibling Parity repository.

.PARAMETER Set
    Which files to make: pictures converted by Parity, pictures muxed by HeifMux, the HEVC test videos,
    or all.

.EXAMPLE
    tools/New-TestImages.ps1
    tools/New-TestImages.ps1 -Set Muxed
#>

# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 bitcooker
[CmdletBinding()]
param(
    [string] $Parity,

    [ValidateSet('All', 'Parity', 'Muxed', 'Video')]
    [string] $Set = 'All'
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
$dataDir = Join-Path $repoRoot 'tests\data'

if (-not $Parity) {
    $Parity = Get-ChildItem (Join-Path $repoRoot '..\Parity\build') -Recurse -Filter parity.exe -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if ($Set -in 'All', 'Parity' -and (-not $Parity -or -not (Test-Path $Parity))) {
    throw 'parity.exe not found. Build the Parity repository or pass -Parity.'
}
if (-not (Get-Command magick -ErrorAction SilentlyContinue)) {
    throw 'ImageMagick (magick) is required.'
}
$heifMux = Join-Path $repoRoot 'out\bin\x64\Release\HeifMux.exe'
if ($Set -ne 'Parity') {
    if (-not (Get-Command ffmpeg -ErrorAction SilentlyContinue)) {
        throw 'FFmpeg with libx265 is required.'
    }
    if (-not (Test-Path $heifMux)) {
        throw "$heifMux not found. Build the solution first: tools/Build.ps1"
    }
}

function Invoke-Native {
    param([string] $File, [string[]] $Arguments)
    & $File @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$File failed with exit code $LASTEXITCODE."
    }
}

# Draws the quadrant picture as it must be displayed.
function New-Quadrants([int] $Width, [int] $Height, [string] $Path) {
    $w = [int][math]::Floor($Width / 2)
    $h = [int][math]::Floor($Height / 2)
    Invoke-Native magick @(
        '-size', "${Width}x$Height", 'xc:#F0F0F0',
        '-fill', '#DC2828', '-draw', "rectangle 0,0 $($w - 1),$($h - 1)",
        '-fill', '#28C83C', '-draw', "rectangle $w,0 $($Width - 1),$($h - 1)",
        '-fill', '#283CDC', '-draw', "rectangle 0,$h $($w - 1),$($Height - 1)",
        $Path)
}

# Inserts an EXIF segment with only the Orientation tag directly after the JPEG start marker.
function Set-ExifOrientation([string] $Path, [int] $Orientation) {
    $jpeg = [IO.File]::ReadAllBytes($Path)
    $exif = [byte[]]@(
        0xFF, 0xE1, 0x00, 0x22,                         # APP1, length 34
        0x45, 0x78, 0x69, 0x66, 0x00, 0x00,             # "Exif\0\0"
        0x4D, 0x4D, 0x00, 0x2A, 0x00, 0x00, 0x00, 0x08, # big-endian TIFF header, IFD at 8
        0x00, 0x01,                                     # one entry
        0x01, 0x12, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01, # Orientation, SHORT, count 1
        0x00, [byte]$Orientation, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00)                         # no next IFD
    [IO.File]::WriteAllBytes($Path, [byte[]]($jpeg[0..1] + $exif + $jpeg[2..($jpeg.Length - 1)]))
}

function Get-S15Fixed16([double] $Value) {
    Get-BigEndian32 ([uint32]([int][math]::Round($Value * 65536) -band 0xFFFFFFFFL))
}

function Get-BigEndian32([uint32] $Value) {
    [byte[]]@((($Value -shr 24) -band 0xFF), (($Value -shr 16) -band 0xFF), (($Value -shr 8) -band 0xFF), ($Value -band 0xFF))
}

function Get-Ascii([string] $Text) {
    [Text.Encoding]::ASCII.GetBytes($Text)
}

# Concatenates byte arrays and single bytes into one byte array.
function Join-Bytes {
    , [byte[]]@($args | ForEach-Object { $_ })
}

# Writes a small ICC v2 display profile with Display P3 primaries and a gamma of 2.2, made for the tests.
function New-TestIccProfile([string] $Path) {
    $zero4 = [byte[]]::new(4)
    $xyz = { param($x, $y, $z) Join-Bytes (Get-Ascii 'XYZ ') $zero4 (Get-S15Fixed16 $x) (Get-S15Fixed16 $y) (Get-S15Fixed16 $z) }
    $description = 'Parity test P3'
    $tags = [ordered]@{
        # textDescriptionType: ASCII description, then empty Unicode and ScriptCode descriptions.
        'desc' = Join-Bytes (Get-Ascii 'desc') $zero4 (Get-BigEndian32 ($description.Length + 1)) (Get-Ascii $description) 0 `
            $zero4 $zero4 ([byte[]]::new(3)) ([byte[]]::new(67))
        'cprt' = Join-Bytes (Get-Ascii 'text') $zero4 (Get-Ascii 'No copyright, test data') 0
        'wtpt' = & $xyz 0.9642 1.0 0.8249
        'rXYZ' = & $xyz 0.5151 0.2412 -0.0011
        'gXYZ' = & $xyz 0.2920 0.6922 0.0419
        'bXYZ' = & $xyz 0.1571 0.0666 0.7841
        'rTRC' = Join-Bytes (Get-Ascii 'curv') $zero4 (Get-BigEndian32 1) 0x02 0x33
    }
    $tags['gTRC'] = $tags['rTRC']
    $tags['bTRC'] = $tags['rTRC']

    $dataOffset = 128 + 4 + 12 * $tags.Count
    $table = [Collections.Generic.List[byte]]::new([byte[]](Get-BigEndian32 $tags.Count))
    $data = [Collections.Generic.List[byte]]::new()
    foreach ($name in $tags.Keys) {
        $bytes = $tags[$name]
        $table.AddRange((Join-Bytes (Get-Ascii $name) (Get-BigEndian32 ($dataOffset + $data.Count)) (Get-BigEndian32 $bytes.Length)))
        $data.AddRange($bytes)
        while ($data.Count % 4) { $data.Add(0) }
    }

    # Size, preferred CMM, version 2.1, class, colour space, PCS, date (2026-12-24), signature and
    # platform, flags to rendering intent, D50 illuminant, creator, profile ID and reserved bytes.
    $header = Join-Bytes (Get-BigEndian32 (128 + $table.Count + $data.Count)) $zero4 0x02 0x10 0x00 0x00 `
        (Get-Ascii 'mntrRGB XYZ ') 0x07 0xEA 0x00 0x0C 0x00 0x18 ([byte[]]::new(6)) (Get-Ascii 'acspMSFT') `
        ([byte[]]::new(24)) (Get-S15Fixed16 0.9642) (Get-S15Fixed16 1.0) (Get-S15Fixed16 0.8249) ([byte[]]::new(48))
    [IO.File]::WriteAllBytes($Path, (Join-Bytes $header $table.ToArray() $data.ToArray()))
}

# Writes a binary PPM with 16 bits per channel. 'Pixel' maps (x, y) to three values from 0 to 65535.
function New-Ppm16([int] $Width, [int] $Height, [string] $Path, [scriptblock] $Pixel) {
    # One LF after each field: PPM allows a single whitespace byte before the pixel data.
    $header = [Text.Encoding]::ASCII.GetBytes("P6`n$Width $Height`n65535`n")
    $data = [byte[]]::new($Width * $Height * 6)
    $i = 0
    for ($y = 0; $y -lt $Height; $y++) {
        for ($x = 0; $x -lt $Width; $x++) {
            foreach ($value in (& $Pixel $x $y)) {
                $v = [int][math]::Round([math]::Min([math]::Max($value, 0), 65535))
                $data[$i++] = [byte]($v -shr 8)
                $data[$i++] = [byte]($v -band 0xFF)
            }
        }
    }
    [IO.File]::WriteAllBytes((Join-Path (Get-Location) $Path), [byte[]]($header + $data))
}

# Quadrant colours as 16-bit values, chosen by position.
function Get-Quadrant([int] $X, [int] $Y, [int] $Width, [int] $Height, $TopLeft, $TopRight, $BottomLeft, $BottomRight) {
    $right = $X -ge [math]::Floor($Width / 2)
    $bottom = $Y -ge [math]::Floor($Height / 2)
    if ($bottom) { if ($right) { $BottomRight } else { $BottomLeft } } else { if ($right) { $TopRight } else { $TopLeft } }
}

function ConvertTo-Pq([double] $Nits) {
    $m1 = 2610 / 16384; $m2 = 2523 / 4096 * 128; $c1 = 3424 / 4096; $c2 = 2413 / 4096 * 32; $c3 = 2392 / 4096 * 32
    $y = [math]::Pow($Nits / 10000, $m1)
    [math]::Pow(($c1 + $c2 * $y) / (1 + $c3 * $y), $m2)
}

function ConvertTo-Hlg([double] $Scene) {
    $a = 0.17883277; $b = 0.28466892; $c = 0.55991073
    if ($Scene -le 1 / 12) { [math]::Sqrt(3 * $Scene) } else { $a * [math]::Log(12 * $Scene - $b) + $c }
}

# Encodes a PPM or PGM losslessly to raw HEVC with x265, in full range with the given signalling.
function ConvertTo-Hevc([string] $Source, [string] $Target, [string] $PixelFormat, [string] $Matrix,
                        [string] $Primaries, [string] $Transfer, [string] $MatrixName) {
    $filter = if ($PixelFormat -eq 'gray') { 'format=gray' } else { "scale=out_color_matrix=${Matrix}:out_range=full,format=$PixelFormat" }
    $x265 = "log-level=error:lossless=1:range=full"
    if ($Primaries) { $x265 += ":colorprim=${Primaries}:transfer=${Transfer}:colormatrix=$MatrixName" }
    Invoke-Native ffmpeg @('-hide_banner', '-loglevel', 'error', '-y', '-i', $Source, '-vf', $filter, '-c:v', 'libx265',
        '-x265-params', $x265, '-frames:v', '1', '-f', 'hevc', $Target)
}

$work = Join-Path ([IO.Path]::GetTempPath()) "parity-hevc-testimages-$PID"
New-Item -ItemType Directory -Force -Path $work, $dataDir | Out-Null
try {
    Push-Location $work

    if ($Set -in 'All', 'Parity') {
    # Small single-image pictures, one per EXIF orientation. The stored pixels are the displayed
    # picture transformed by the inverse of the orientation, so all of them display the same.
    New-Quadrants 96 64 'canonical.png'
    $inverse = @{ 1 = @(); 2 = @('-flop'); 3 = @('-rotate', '180'); 4 = @('-flip'); 5 = @('-transpose')
                  6 = @('-rotate', '270'); 7 = @('-transverse'); 8 = @('-rotate', '90') }
    foreach ($orientation in 1..8) {
        $jpeg = Join-Path $work "orientation-$orientation.jpg"
        Invoke-Native magick (@('canonical.png') + $inverse[$orientation] + @('-quality', '95', $jpeg))
        Set-ExifOrientation $jpeg $orientation
    }

    # Odd size: tests cropping to a size that 4:2:0 coding cannot represent exactly.
    New-Quadrants 97 65 'odd-size.png'
    Invoke-Native magick @('odd-size.png', '-quality', '95', 'odd-size.jpg')

    # Above 8.9 megapixels Parity writes a grid; 4000 x 2250 leaves partial tiles at the edges.
    New-Quadrants 4000 2250 'grid.png'
    Invoke-Native magick @('grid.png', '-quality', '95', 'grid.jpg')

    # Embedded ICC profile.
    New-TestIccProfile (Join-Path $dataDir 'test-p3.icc')
    Invoke-Native magick @('canonical.png', '-profile', (Join-Path $dataDir 'test-p3.icc'), '-quality', '95', 'icc.jpg')

    Invoke-Native $Parity (@('--to', 'heic', '--quality', '90', '--on-conflict', 'overwrite', '--output', $dataDir) +
        @(Get-ChildItem -Filter *.jpg | ForEach-Object FullName))

    # Not HEVC: an AVIF file, which the decoder must decline.
    Invoke-Native magick @('canonical.png', (Join-Path $dataDir 'not-hevc.avif'))
    }

    if ($Set -in 'All', 'Muxed') {
        $red = @((0xDC * 257), (0x28 * 257), (0x28 * 257)); $green = @((0x28 * 257), (0xC8 * 257), (0x3C * 257))
        $blue = @((0x28 * 257), (0x3C * 257), (0xDC * 257)); $grey = @((0xF0 * 257), (0xF0 * 257), (0xF0 * 257))
        $quadrants = { param($x, $y) Get-Quadrant $x $y 96 64 $red $green $blue $grey }

        # 10-bit SDR (BT.709, sRGB curve), and a grey ramp that 8 bits would show in 256 steps.
        New-Ppm16 96 64 'quadrants.ppm' $quadrants
        ConvertTo-Hevc 'quadrants.ppm' '10bit.hevc' 'yuv420p10le' 'bt709' 'bt709' 'iec61966-2-1' 'bt709'
        Invoke-Native $heifMux @('--out', (Join-Path $dataDir '10bit.heic'), '--image', '10bit.hevc', '--nclx', '1,13,1,1')
        New-Ppm16 1024 16 'ramp.ppm' { param($x, $y) $v = $x * 65535 / 1023; @($v, $v, $v) }
        ConvertTo-Hevc 'ramp.ppm' 'ramp.hevc' 'yuv444p10le' 'bt709' 'bt709' 'iec61966-2-1' 'bt709'
        Invoke-Native $heifMux @('--out', (Join-Path $dataDir 'gradient-10bit.heic'), '--image', 'ramp.hevc', '--nclx', '1,13,1,1')

        # HDR, BT.2020 primaries: grey at 100, 203 (reference white) and 1000 cd/m2, and sRGB's red at
        # 100 cd/m2. PQ stores light levels; HLG stores scene light (0.75 is reference white).
        $sRgbRedIn2020 = @(0.6274, 0.0691, 0.0164)
        $pq = { param([double] $nits) (ConvertTo-Pq $nits) * 65535 }
        New-Ppm16 96 64 'pq.ppm' { param($x, $y)
            Get-Quadrant $x $y 96 64 (@(100, 100, 100) | % { & $pq $_ }) (@(203, 203, 203) | % { & $pq $_ }) (@(1000, 1000, 1000) | % { & $pq $_ }) ($sRgbRedIn2020 | % { & $pq ($_ * 100) }) }
        ConvertTo-Hevc 'pq.ppm' 'pq.hevc' 'yuv420p10le' 'bt2020' 'bt2020' 'smpte2084' 'bt2020nc'
        Invoke-Native $heifMux @('--out', (Join-Path $dataDir 'pq.heic'), '--image', 'pq.hevc', '--nclx', '9,16,9,1')
        New-Ppm16 96 64 'hlg.ppm' { param($x, $y)
            Get-Quadrant $x $y 96 64 @(32768, 32768, 32768) @(49151, 49151, 49151) @(65535, 65535, 65535) ($sRgbRedIn2020 | % { (ConvertTo-Hlg ($_ * 0.265)) * 65535 }) }
        ConvertTo-Hevc 'hlg.ppm' 'hlg.hevc' 'yuv420p10le' 'bt2020' 'bt2020' 'arib-std-b67' 'bt2020nc'
        Invoke-Native $heifMux @('--out', (Join-Path $dataDir 'hlg.heic'), '--image', 'hlg.hevc', '--nclx', '9,18,9,1')

        # Alpha: opaque, half and fully transparent quadrants, coded as an auxiliary picture.
        ConvertTo-Hevc 'quadrants.ppm' 'colour8.hevc' 'yuv420p' 'bt709' 'bt709' 'iec61966-2-1' 'bt709'
        Invoke-Native magick @('-size', '96x64', 'xc:white', '-fill', 'gray50', '-draw', 'rectangle 48,0 95,31',
            '-fill', 'black', '-draw', 'rectangle 48,32 95,63', '-depth', '8', 'alpha.pgm')
        ConvertTo-Hevc 'alpha.pgm' 'alpha.hevc' 'gray' '' '' '' ''
        Invoke-Native $heifMux @('--out', (Join-Path $dataDir 'alpha.heic'), '--image', 'colour8.hevc', '--nclx', '1,13,1,1', '--alpha', 'alpha.hevc')

        # Two top-level pictures: the quadrants (primary) and a 48 x 32 blue one.
        New-Ppm16 48 32 'blue.ppm' { param($x, $y) $blue }
        ConvertTo-Hevc 'blue.ppm' 'blue.hevc' 'yuv420p' 'bt709' 'bt709' 'iec61966-2-1' 'bt709'
        Invoke-Native $heifMux @('--out', (Join-Path $dataDir 'multi.heic'), '--image', 'colour8.hevc', '--nclx', '1,13,1,1',
            '--image', 'blue.hevc', '--nclx', '1,13,1,1')
    }
    if ($Set -in 'All', 'Video') {
        # Frame N is flat grey at luma 16 + 20 N (8-bit) or 64 + 80 N (10-bit), losslessly coded with
        # B-frames, so decoders must reorder. MP4 for Media Foundation's source reader, raw for libde265.
        $gop = 'log-level=error:lossless=1:bframes=3:keyint=10:min-keyint=10:scenecut=0'
        Invoke-Native ffmpeg @('-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
            'color=c=black:s=64x48:r=10:d=1,format=yuv420p,geq=lum=16+20*N:cb=128:cr=128',
            '-c:v', 'libx265', '-x265-params', $gop, '-tag:v', 'hvc1', (Join-Path $dataDir 'video-8bit.mp4'))
        Invoke-Native ffmpeg @('-hide_banner', '-loglevel', 'error', '-y', '-i', (Join-Path $dataDir 'video-8bit.mp4'),
            '-c:v', 'copy', '-bsf:v', 'hevc_mp4toannexb', '-f', 'hevc', (Join-Path $dataDir 'video-8bit.hevc'))
        # 10-bit, with a size that is not a multiple of the coding block size (cropped by the decoder).
        Invoke-Native ffmpeg @('-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
            'color=c=black:s=66x50:r=10:d=0.8,format=yuv420p10le,geq=lum=64+80*N:cb=512:cr=512',
            '-c:v', 'libx265', '-x265-params', $gop, '-tag:v', 'hvc1', (Join-Path $dataDir 'video-10bit.mp4'))
        # HRD parameters in the SPS, which the parser must get past.
        Invoke-Native ffmpeg @('-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i', 'testsrc2=s=64x48:d=0.1:r=10',
            '-vf', 'format=yuv420p', '-c:v', 'libx265', '-x265-params',
            'log-level=error:hrd=1:vbv-bufsize=1000:vbv-maxrate=1000', '-frames:v', '1', '-f', 'hevc',
            (Join-Path $dataDir 'hrd.hevc'))
        # Over a megapixel, so decoded on the GPU when there is one: two shades of luma, unequal chroma.
        Invoke-Native ffmpeg @('-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
            'color=c=black:s=1280x834:r=10:d=1,format=yuv420p,geq=lum=if(lt(X\,640)\,16+20*N\,235-20*N):cb=90:cr=170',
            '-c:v', 'libx265', '-x265-params', 'log-level=error:bframes=3:keyint=10:min-keyint=10:scenecut=0',
            '-bsf:v', 'hevc_mp4toannexb', '-f', 'hevc', (Join-Path $dataDir 'video-hd.hevc'))
    }
}
finally {
    Pop-Location
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
}

Get-ChildItem $dataDir -File | Format-Table Name, Length
