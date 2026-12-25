// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace parity::hevc
{
    // Parameters of one coded HEVC picture, as needed to decode it with DirectX Video Acceleration in the
    // short slice format (the GPU parses slice headers itself). Only what HEIF photos use is accepted: a
    // single intra (IRAP) picture in 4:2:0 with 8 or 10 bits, Main or Main 10 tools; everything else is
    // reported as unsupported so that the software decoder takes over.

    struct ShortTermRps
    {
        uint8_t numNegative = 0;
        uint8_t numPositive = 0;
        std::array<int32_t, 16> deltaS0{};
        std::array<int32_t, 16> deltaS1{};

        [[nodiscard]] uint32_t NumDeltaPocs() const noexcept
        {
            return uint32_t{numNegative} + numPositive;
        }
    };

    // Scaling lists in coded (up-right diagonal) order, which is the order DXVA expects.
    struct ScalingLists
    {
        std::array<std::array<uint8_t, 16>, 6> size4x4{};
        std::array<std::array<uint8_t, 64>, 6> size8x8{};
        std::array<std::array<uint8_t, 64>, 6> size16x16{};
        std::array<std::array<uint8_t, 64>, 2> size32x32{};
        std::array<uint8_t, 6> dc16x16{};
        std::array<uint8_t, 2> dc32x32{};

        [[nodiscard]] static ScalingLists Default();
    };

    struct ColourDescription
    {
        uint16_t primaries = 2;
        uint16_t transfer = 2;
        uint16_t matrix = 2;
        bool fullRange = false;
    };

    struct Sps
    {
        bool valid = false;
        uint8_t profileIdc = 0;
        uint8_t chromaFormatIdc = 0;
        bool separateColourPlane = false;
        uint32_t width = 0; // coded size in luma samples
        uint32_t height = 0;
        uint32_t cropLeft = 0; // conformance window, in luma samples
        uint32_t cropRight = 0;
        uint32_t cropTop = 0;
        uint32_t cropBottom = 0;
        uint8_t bitDepthLuma = 8;
        uint8_t bitDepthChroma = 8;
        uint8_t log2MaxPocLsb = 4;
        uint8_t maxDecPicBufferingMinus1 = 0;
        uint8_t log2MinCbSize = 3;
        uint8_t log2DiffMaxMinCbSize = 0;
        uint8_t log2MinTbSize = 2;
        uint8_t log2DiffMaxMinTbSize = 0;
        uint8_t maxTransformHierarchyDepthInter = 0;
        uint8_t maxTransformHierarchyDepthIntra = 0;
        bool scalingListEnabled = false;
        ScalingLists scalingLists;
        bool ampEnabled = false;
        bool saoEnabled = false;
        bool pcmEnabled = false;
        uint8_t pcmBitDepthLumaMinus1 = 0;
        uint8_t pcmBitDepthChromaMinus1 = 0;
        uint8_t log2MinPcmCbSizeMinus3 = 0;
        uint8_t log2DiffMaxMinPcmCbSize = 0;
        bool pcmLoopFilterDisabled = false;
        std::vector<ShortTermRps> shortTermRps;
        bool longTermRefPicsPresent = false;
        uint8_t numLongTermRefPicsSps = 0;
        bool temporalMvpEnabled = false;
        bool strongIntraSmoothingEnabled = false;
        ColourDescription colour;
        bool usesExtensions = false; // range or other extension tools that Main and Main 10 lack
    };

    struct Pps
    {
        bool valid = false;
        uint8_t spsId = 0;
        bool dependentSliceSegmentsEnabled = false;
        bool outputFlagPresent = false;
        uint8_t numExtraSliceHeaderBits = 0;
        bool signDataHidingEnabled = false;
        bool cabacInitPresent = false;
        uint8_t numRefIdxL0DefaultActiveMinus1 = 0;
        uint8_t numRefIdxL1DefaultActiveMinus1 = 0;
        int8_t initQpMinus26 = 0;
        bool constrainedIntraPred = false;
        bool transformSkipEnabled = false;
        bool cuQpDeltaEnabled = false;
        uint8_t diffCuQpDeltaDepth = 0;
        int8_t cbQpOffset = 0;
        int8_t crQpOffset = 0;
        bool sliceChromaQpOffsetsPresent = false;
        bool weightedPred = false;
        bool weightedBipred = false;
        bool transquantBypassEnabled = false;
        bool tilesEnabled = false;
        bool entropyCodingSyncEnabled = false;
        uint8_t numTileColumnsMinus1 = 0;
        uint8_t numTileRowsMinus1 = 0;
        bool uniformSpacing = true;
        std::array<uint16_t, 19> columnWidthMinus1{};
        std::array<uint16_t, 21> rowHeightMinus1{};
        bool loopFilterAcrossTilesEnabled = true;
        bool loopFilterAcrossSlicesEnabled = false;
        bool deblockingFilterOverrideEnabled = false;
        bool deblockingFilterDisabled = false;
        int8_t betaOffsetDiv2 = 0;
        int8_t tcOffsetDiv2 = 0;
        bool scalingListDataPresent = false;
        ScalingLists scalingLists;
        bool listsModificationPresent = false;
        uint8_t log2ParallelMergeLevelMinus2 = 0;
        bool sliceSegmentHeaderExtensionPresent = false;
        bool usesExtensions = false;
    };

    // A slice NAL unit inside the pushed data, without its length prefix.
    struct SliceData
    {
        size_t offset = 0;
        size_t size = 0;
    };

    struct PictureInfo
    {
        Sps sps;
        Pps pps;
        bool idr = false;
        int32_t pictureOrderCount = 0;
        uint16_t shortTermRpsBitsInSlice = 0;
        uint8_t numDeltaPocsOfRefRpsIdx = 0;
        std::vector<SliceData> slices;

        // The picture size after the conformance window.
        [[nodiscard]] uint32_t OutputWidth() const noexcept
        {
            return sps.width - sps.cropLeft - sps.cropRight;
        }

        [[nodiscard]] uint32_t OutputHeight() const noexcept
        {
            return sps.height - sps.cropTop - sps.cropBottom;
        }

        // The scaling lists in effect, or nothing when scaling lists are off.
        [[nodiscard]] const ScalingLists* EffectiveScalingLists() const noexcept;
    };

    struct ParseResult
    {
        std::optional<PictureInfo> picture;
        std::string unsupported; // why there is no picture
    };

    // Parses data in libheif's decoder input format: NAL units, each preceded by a 4-byte big-endian
    // length. Never throws for bad data; reports it as unsupported instead.
    [[nodiscard]] ParseResult ParsePicture(std::span<const uint8_t> data);

    // What the first sequence parameter set says about the pictures to come.
    struct SequenceInfo
    {
        uint32_t width = 0; // after the conformance window
        uint32_t height = 0;
        uint8_t bitDepth = 8;
        uint8_t chromaFormatIdc = 1;
        ColourDescription colour;
        bool usesExtensions = false; // tools that Main and Main 10 lack
    };

    // Finds and parses the first SPS in an Annex B byte stream (start codes) or in NAL units with 4-byte
    // lengths. Nothing when there is no valid SPS. Never throws.
    [[nodiscard]] std::optional<SequenceInfo> ParseSequenceInfo(std::span<const uint8_t> data) noexcept;

    // True when 'data' is NAL units with 4-byte big-endian lengths that cover it exactly. Such data can
    // start with 00 00 01 (a length of 256 to 511), so this is checked before looking for start codes.
    [[nodiscard]] bool IsLengthPrefixed(std::span<const uint8_t> data) noexcept;
}
