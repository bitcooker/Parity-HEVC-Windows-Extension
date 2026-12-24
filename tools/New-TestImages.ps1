#Requires -Version 7
<#
.SYNOPSIS
    Regenerates the HEIC test images in tests/data.

.DESCRIPTION
    Draws test pictures with ImageMagick, saves them as JPEG (with EXIF orientation or an embedded ICC
    profile where needed) and converts them to HEIC with Parity, which stores EXIF orientation as HEIF
    rotation and mirroring, copies ICC profiles byte for byte, and writes pictures above 8.9 megapixels
    as grids. The outputs are committed, so this script is only needed to change them.

    Every picture shows four quadrants, as displayed: red top left, green top right, blue bottom left,
    light grey bottom right. Tests check the quadrant colours, which reveals wrong rotation, mirroring,
    channel order and cropping.

.PARAMETER Parity
    Path of parity.exe. Defaults to a build in the sibling Parity repository.

.EXAMPLE
    tools/New-TestImages.ps1
#>
[CmdletBinding()]
param(
    [string] $Parity
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
$dataDir = Join-Path $repoRoot 'tests\data'

if (-not $Parity) {
    $Parity = Get-ChildItem (Join-Path $repoRoot '..\Parity\build') -Recurse -Filter parity.exe -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $Parity -or -not (Test-Path $Parity)) {
    throw 'parity.exe not found. Build the Parity repository or pass -Parity.'
}
if (-not (Get-Command magick -ErrorAction SilentlyContinue)) {
    throw 'ImageMagick (magick) is required.'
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

$work = Join-Path ([IO.Path]::GetTempPath()) "parity-hevc-testimages-$PID"
New-Item -ItemType Directory -Force -Path $work, $dataDir | Out-Null
try {
    Push-Location $work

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
finally {
    Pop-Location
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
}

Get-ChildItem $dataDir -File | Format-Table Name, Length
