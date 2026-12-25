// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HevcBitstream.h"

#include <algorithm>
#include <stdexcept>

namespace parity::hevc
{
    namespace
    {
        // Thrown inside the parser; ParsePicture turns it into an "unsupported" result.
        struct ParseError
        {
            const char* reason;
        };

        [[noreturn]] void Fail(const char* reason)
        {
            throw ParseError{reason};
        }

        void Require(bool condition, const char* reason)
        {
            if (!condition)
            {
                Fail(reason);
            }
        }

        // Removes emulation-prevention bytes (00 00 03) from a NAL unit, up to 'limit' output bytes.
        std::vector<uint8_t> ToRbsp(std::span<const uint8_t> nal, size_t limit)
        {
            std::vector<uint8_t> rbsp;
            rbsp.reserve(std::min(nal.size(), limit));
            int zeros = 0;
            for (size_t i = 0; i < nal.size() && rbsp.size() < limit; ++i)
            {
                const uint8_t byte = nal[i];
                if (zeros >= 2 && byte == 3)
                {
                    zeros = 0;
                    continue;
                }
                zeros = byte == 0 ? zeros + 1 : 0;
                rbsp.push_back(byte);
            }
            return rbsp;
        }

        class BitReader
        {
        public:
            explicit BitReader(std::span<const uint8_t> data) : data_(data)
            {
            }

            uint32_t Bits(int count)
            {
                uint32_t value = 0;
                for (int i = 0; i < count; ++i)
                {
                    Require(position_ < data_.size() * 8, "header ends early");
                    const uint32_t bit = (data_[position_ / 8] >> (7 - position_ % 8)) & 1u;
                    value = (value << 1) | bit;
                    ++position_;
                }
                return value;
            }

            bool Flag()
            {
                return Bits(1) != 0;
            }

            void Skip(size_t count)
            {
                Require(count <= data_.size() * 8 - position_, "header ends early");
                position_ += count;
            }

            uint32_t Ue()
            {
                int zeros = 0;
                while (Bits(1) == 0)
                {
                    Require(++zeros < 32, "invalid Exp-Golomb code");
                }
                return static_cast<uint32_t>((uint64_t{1} << zeros) - 1 + Bits(zeros));
            }

            int32_t Se()
            {
                const uint32_t code = Ue();
                const int64_t magnitude = (int64_t{code} + 1) / 2;
                return static_cast<int32_t>((code & 1) != 0 ? magnitude : -magnitude);
            }

            // ue(v) with an inclusive upper bound.
            uint32_t Ue(uint32_t maximum, const char* what)
            {
                const uint32_t value = Ue();
                Require(value <= maximum, what);
                return value;
            }

            int32_t Se(int32_t minimum, int32_t maximum, const char* what)
            {
                const int32_t value = Se();
                Require(value >= minimum && value <= maximum, what);
                return value;
            }

            [[nodiscard]] size_t Position() const noexcept
            {
                return position_;
            }

        private:
            std::span<const uint8_t> data_;
            size_t position_ = 0;
        };

        // ITU-T H.265 table 7-6, in coded order.
        constexpr std::array<uint8_t, 64> kDefaultIntra = {
            16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 16, 17, 16, 17, 18, 17, 18, 18, 17, 18, 21,
            19, 20, 21, 20, 19, 21, 24, 22, 22, 24, 24, 22, 22, 24, 25, 25, 27, 30, 27, 25, 25, 29,
            31, 35, 35, 31, 29, 36, 41, 44, 41, 36, 47, 54, 54, 47, 65, 70, 65, 88, 88, 115};
        constexpr std::array<uint8_t, 64> kDefaultInter = {
            16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 17, 17, 17, 17, 18, 18, 18, 18, 18, 18, 20,
            20, 20, 20, 20, 20, 20, 24, 24, 24, 24, 24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 28,
            28, 28, 28, 28, 28, 33, 33, 33, 33, 33, 41, 41, 41, 41, 54, 54, 54, 71, 71, 91};

        // The list for (sizeId, matrixId); sizeId 3 uses matrixId 0 and 3 only.
        std::span<uint8_t> List(ScalingLists& lists, uint32_t sizeId, uint32_t matrixId)
        {
            switch (sizeId)
            {
            case 0:
                return lists.size4x4[matrixId];
            case 1:
                return lists.size8x8[matrixId];
            case 2:
                return lists.size16x16[matrixId];
            default:
                return lists.size32x32[matrixId / 3];
            }
        }

        uint8_t* Dc(ScalingLists& lists, uint32_t sizeId, uint32_t matrixId)
        {
            if (sizeId == 2)
            {
                return &lists.dc16x16[matrixId];
            }
            if (sizeId == 3)
            {
                return &lists.dc32x32[matrixId / 3];
            }
            return nullptr;
        }

        void SetDefault(ScalingLists& lists, uint32_t sizeId, uint32_t matrixId)
        {
            const std::span<uint8_t> list = List(lists, sizeId, matrixId);
            if (sizeId == 0)
            {
                std::fill(list.begin(), list.end(), uint8_t{16});
            }
            else
            {
                const auto& source = matrixId < 3 ? kDefaultIntra : kDefaultInter;
                std::copy(source.begin(), source.end(), list.begin());
            }
            if (uint8_t* dc = Dc(lists, sizeId, matrixId))
            {
                *dc = 16;
            }
        }

        // ITU-T H.265 7.3.4.
        ScalingLists ParseScalingListData(BitReader& reader)
        {
            ScalingLists lists;
            for (uint32_t sizeId = 0; sizeId < 4; ++sizeId)
            {
                const uint32_t step = sizeId == 3 ? 3 : 1;
                for (uint32_t matrixId = 0; matrixId < 6; matrixId += step)
                {
                    if (!reader.Flag()) // scaling_list_pred_mode_flag
                    {
                        const uint32_t delta = reader.Ue(matrixId / step, "invalid scaling list reference");
                        if (delta == 0)
                        {
                            SetDefault(lists, sizeId, matrixId);
                        }
                        else
                        {
                            const uint32_t reference = matrixId - delta * step;
                            const std::span<uint8_t> from = List(lists, sizeId, reference);
                            const std::span<uint8_t> to = List(lists, sizeId, matrixId);
                            std::copy(from.begin(), from.end(), to.begin());
                            if (uint8_t* dc = Dc(lists, sizeId, matrixId))
                            {
                                *dc = *Dc(lists, sizeId, reference);
                            }
                        }
                        continue;
                    }
                    int nextCoefficient = 8;
                    if (sizeId > 1)
                    {
                        nextCoefficient = reader.Se(-7, 247, "invalid scaling list DC") + 8;
                        *Dc(lists, sizeId, matrixId) = static_cast<uint8_t>(nextCoefficient);
                    }
                    const std::span<uint8_t> list = List(lists, sizeId, matrixId);
                    for (uint8_t& coefficient : list)
                    {
                        const int delta = reader.Se(-128, 127, "invalid scaling list delta");
                        nextCoefficient = (nextCoefficient + delta + 256) % 256;
                        Require(nextCoefficient != 0, "zero scaling factor");
                        coefficient = static_cast<uint8_t>(nextCoefficient);
                    }
                }
            }
            return lists;
        }

        // ITU-T H.265 7.3.7 and 7.4.8. 'sets' holds the sets parsed so far (the SPS's sets when parsing
        // a slice header's own set).
        ShortTermRps ParseShortTermRps(BitReader& reader, uint32_t index, const std::vector<ShortTermRps>& sets,
                                       uint32_t setCount, uint8_t* numDeltaPocsOfRef)
        {
            ShortTermRps rps;
            const bool predicted = index != 0 && reader.Flag(); // inter_ref_pic_set_prediction_flag
            if (predicted)
            {
                const uint32_t deltaIdxMinus1 = index == setCount ? reader.Ue(index - 1, "invalid RPS reference") : 0;
                const uint32_t referenceIndex = index - (deltaIdxMinus1 + 1);
                const ShortTermRps& reference = sets.at(referenceIndex);
                const bool sign = reader.Flag();
                const int32_t absDeltaRps = static_cast<int32_t>(reader.Ue(32767, "invalid RPS delta")) + 1;
                const int32_t deltaRps = sign ? -absDeltaRps : absDeltaRps;
                const uint32_t count = reference.NumDeltaPocs();
                if (numDeltaPocsOfRef != nullptr)
                {
                    *numDeltaPocsOfRef = static_cast<uint8_t>(count);
                }
                std::array<bool, 33> useDelta{};
                for (uint32_t j = 0; j <= count; ++j)
                {
                    const bool used = reader.Flag();
                    useDelta[j] = used || reader.Flag();
                }

                auto add = [](std::array<int32_t, 16>& list, uint8_t& n, int32_t value) {
                    Require(n < list.size(), "too many reference pictures");
                    list[n++] = value;
                };
                // Equations 7-61 and 7-62.
                for (int j = int{reference.numPositive} - 1; j >= 0; --j)
                {
                    const int32_t dPoc = reference.deltaS1[j] + deltaRps;
                    if (dPoc < 0 && useDelta[reference.numNegative + j])
                    {
                        add(rps.deltaS0, rps.numNegative, dPoc);
                    }
                }
                if (deltaRps < 0 && useDelta[count])
                {
                    add(rps.deltaS0, rps.numNegative, deltaRps);
                }
                for (uint32_t j = 0; j < reference.numNegative; ++j)
                {
                    const int32_t dPoc = reference.deltaS0[j] + deltaRps;
                    if (dPoc < 0 && useDelta[j])
                    {
                        add(rps.deltaS0, rps.numNegative, dPoc);
                    }
                }
                for (int j = int{reference.numNegative} - 1; j >= 0; --j)
                {
                    const int32_t dPoc = reference.deltaS0[j] + deltaRps;
                    if (dPoc > 0 && useDelta[j])
                    {
                        add(rps.deltaS1, rps.numPositive, dPoc);
                    }
                }
                if (deltaRps > 0 && useDelta[count])
                {
                    add(rps.deltaS1, rps.numPositive, deltaRps);
                }
                for (uint32_t j = 0; j < reference.numPositive; ++j)
                {
                    const int32_t dPoc = reference.deltaS1[j] + deltaRps;
                    if (dPoc > 0 && useDelta[reference.numNegative + j])
                    {
                        add(rps.deltaS1, rps.numPositive, dPoc);
                    }
                }
                Require(rps.NumDeltaPocs() <= 16, "too many reference pictures");
                return rps;
            }

            rps.numNegative = static_cast<uint8_t>(reader.Ue(16, "too many reference pictures"));
            rps.numPositive = static_cast<uint8_t>(reader.Ue(16u - rps.numNegative, "too many reference pictures"));
            int32_t poc = 0;
            for (uint32_t i = 0; i < rps.numNegative; ++i)
            {
                poc -= static_cast<int32_t>(reader.Ue(32767, "invalid RPS delta")) + 1;
                rps.deltaS0[i] = poc;
                (void)reader.Flag(); // used_by_curr_pic_s0_flag
            }
            poc = 0;
            for (uint32_t i = 0; i < rps.numPositive; ++i)
            {
                poc += static_cast<int32_t>(reader.Ue(32767, "invalid RPS delta")) + 1;
                rps.deltaS1[i] = poc;
                (void)reader.Flag(); // used_by_curr_pic_s1_flag
            }
            return rps;
        }

        // ITU-T H.265 7.3.3; notes whether the profile is in the Main family.
        void ParseProfileTierLevel(BitReader& reader, uint32_t maxSubLayersMinus1, Sps& sps)
        {
            reader.Skip(2 + 1); // general_profile_space, general_tier_flag
            sps.profileIdc = static_cast<uint8_t>(reader.Bits(5));
            const uint32_t compatibility = reader.Bits(32);
            reader.Skip(4 + 43 + 1 + 8); // source flags, constraint flags, general_level_idc
            // Main, Main 10 or Main Still Picture, directly or by compatibility.
            const bool mainFamily = (sps.profileIdc >= 1 && sps.profileIdc <= 3) ||
                                    (compatibility & ((1u << 30) | (1u << 29) | (1u << 28))) != 0;
            sps.usesExtensions = !mainFamily;
            std::array<bool, 8> profilePresent{};
            std::array<bool, 8> levelPresent{};
            for (uint32_t i = 0; i < maxSubLayersMinus1; ++i)
            {
                profilePresent[i] = reader.Flag();
                levelPresent[i] = reader.Flag();
            }
            if (maxSubLayersMinus1 > 0)
            {
                reader.Skip(2 * (8 - maxSubLayersMinus1));
            }
            for (uint32_t i = 0; i < maxSubLayersMinus1; ++i)
            {
                reader.Skip(profilePresent[i] ? 88 : 0);
                reader.Skip(levelPresent[i] ? 8 : 0);
            }
        }

        // ITU-T H.265 E.2.3, only to get past it.
        void SkipSubLayerHrd(BitReader& reader, uint32_t count, bool subPictures)
        {
            for (uint32_t i = 0; i < count; ++i)
            {
                (void)reader.Ue(); // bit_rate_value_minus1
                (void)reader.Ue(); // cpb_size_value_minus1
                if (subPictures)
                {
                    (void)reader.Ue(); // cpb_size_du_value_minus1
                    (void)reader.Ue(); // bit_rate_du_value_minus1
                }
                reader.Skip(1); // cbr_flag
            }
        }

        // ITU-T H.265 E.2.2 with the common information, only to get past it.
        void SkipHrdParameters(BitReader& reader, uint32_t maxSubLayersMinus1)
        {
            const bool nal = reader.Flag();
            const bool vcl = reader.Flag();
            bool subPictures = false;
            if (nal || vcl)
            {
                subPictures = reader.Flag();
                if (subPictures)
                {
                    reader.Skip(8 + 5 + 1 + 5);
                }
                reader.Skip(4 + 4); // bit_rate_scale, cpb_size_scale
                if (subPictures)
                {
                    reader.Skip(4); // cpb_size_du_scale
                }
                reader.Skip(5 + 5 + 5); // delay lengths
            }
            for (uint32_t i = 0; i <= maxSubLayersMinus1; ++i)
            {
                const bool generalRate = reader.Flag();
                const bool rateWithinCvs = generalRate || reader.Flag();
                bool lowDelay = false;
                if (rateWithinCvs)
                {
                    (void)reader.Ue(); // elemental_duration_in_tc_minus1
                }
                else
                {
                    lowDelay = reader.Flag();
                }
                const uint32_t count = lowDelay ? 1 : reader.Ue(31, "invalid CPB count") + 1;
                if (nal)
                {
                    SkipSubLayerHrd(reader, count, subPictures);
                }
                if (vcl)
                {
                    SkipSubLayerHrd(reader, count, subPictures);
                }
            }
        }

        // The rest of the SPS after the VUI colour description (H.265 7.3.2.2, E.2.1): whether it enables
        // extension tools.
        bool EnablesExtensions(BitReader& reader, bool vui, uint32_t maxSubLayersMinus1)
        {
            if (vui)
            {
                if (reader.Flag()) // chroma_loc_info_present_flag
                {
                    (void)reader.Ue();
                    (void)reader.Ue();
                }
                reader.Skip(3); // neutral_chroma_indication, field_seq, frame_field_info_present
                if (reader.Flag()) // default_display_window_flag
                {
                    for (int i = 0; i < 4; ++i)
                    {
                        (void)reader.Ue();
                    }
                }
                if (reader.Flag()) // vui_timing_info_present_flag
                {
                    reader.Skip(32 + 32); // num_units_in_tick, time_scale
                    if (reader.Flag())    // vui_poc_proportional_to_timing_flag
                    {
                        (void)reader.Ue();
                    }
                    if (reader.Flag()) // vui_hrd_parameters_present_flag
                    {
                        SkipHrdParameters(reader, maxSubLayersMinus1);
                    }
                }
                if (reader.Flag()) // bitstream_restriction_flag
                {
                    reader.Skip(3);
                    for (int i = 0; i < 5; ++i)
                    {
                        (void)reader.Ue();
                    }
                }
            }
            // sps_extension_present_flag, then the range, multilayer, 3D and SCC flags and 4 more bits.
            return reader.Flag() && reader.Bits(8) != 0;
        }

        // ITU-T H.265 7.3.2.2.
        Sps ParseSps(BitReader& reader, uint32_t& id)
        {
            Sps sps;
            reader.Skip(4); // sps_video_parameter_set_id
            const uint32_t maxSubLayersMinus1 = reader.Bits(3);
            Require(maxSubLayersMinus1 <= 6, "invalid sub-layer count");
            reader.Skip(1); // sps_temporal_id_nesting_flag
            ParseProfileTierLevel(reader, maxSubLayersMinus1, sps);
            id = reader.Ue(15, "invalid SPS id");
            sps.chromaFormatIdc = static_cast<uint8_t>(reader.Ue(3, "invalid chroma format"));
            if (sps.chromaFormatIdc == 3)
            {
                sps.separateColourPlane = reader.Flag();
            }
            sps.width = reader.Ue(16888, "invalid picture width");
            sps.height = reader.Ue(16888, "invalid picture height");
            if (reader.Flag()) // conformance_window_flag
            {
                const uint32_t unitX = sps.chromaFormatIdc == 1 || sps.chromaFormatIdc == 2 ? 2 : 1;
                const uint32_t unitY = sps.chromaFormatIdc == 1 ? 2 : 1;
                sps.cropLeft = reader.Ue(8444, "invalid conformance window") * unitX;
                sps.cropRight = reader.Ue(8444, "invalid conformance window") * unitX;
                sps.cropTop = reader.Ue(8444, "invalid conformance window") * unitY;
                sps.cropBottom = reader.Ue(8444, "invalid conformance window") * unitY;
                Require(uint64_t{sps.cropLeft} + sps.cropRight < sps.width &&
                            uint64_t{sps.cropTop} + sps.cropBottom < sps.height,
                        "invalid conformance window");
            }
            sps.bitDepthLuma = static_cast<uint8_t>(reader.Ue(8, "invalid bit depth") + 8);
            sps.bitDepthChroma = static_cast<uint8_t>(reader.Ue(8, "invalid bit depth") + 8);
            sps.log2MaxPocLsb = static_cast<uint8_t>(reader.Ue(12, "invalid POC size") + 4);
            const bool orderingInfoPresent = reader.Flag();
            for (uint32_t i = orderingInfoPresent ? 0 : maxSubLayersMinus1; i <= maxSubLayersMinus1; ++i)
            {
                sps.maxDecPicBufferingMinus1 = static_cast<uint8_t>(reader.Ue(15, "invalid DPB size"));
                (void)reader.Ue(); // sps_max_num_reorder_pics
                (void)reader.Ue(); // sps_max_latency_increase_plus1
            }
            sps.log2MinCbSize = static_cast<uint8_t>(reader.Ue(3, "invalid coding block size") + 3);
            sps.log2DiffMaxMinCbSize = static_cast<uint8_t>(reader.Ue(3, "invalid coding block size"));
            sps.log2MinTbSize = static_cast<uint8_t>(reader.Ue(3, "invalid transform block size") + 2);
            sps.log2DiffMaxMinTbSize = static_cast<uint8_t>(reader.Ue(3, "invalid transform block size"));
            const uint32_t ctbLog2 = uint32_t{sps.log2MinCbSize} + sps.log2DiffMaxMinCbSize;
            Require(ctbLog2 >= 4 && ctbLog2 <= 6, "invalid coding tree block size");
            Require(sps.log2MinTbSize < sps.log2MinCbSize &&
                        uint32_t{sps.log2MinTbSize} + sps.log2DiffMaxMinTbSize <= std::min(ctbLog2, 5u),
                    "invalid transform block size");
            sps.maxTransformHierarchyDepthInter = static_cast<uint8_t>(reader.Ue(4, "invalid transform depth"));
            sps.maxTransformHierarchyDepthIntra = static_cast<uint8_t>(reader.Ue(4, "invalid transform depth"));
            sps.scalingListEnabled = reader.Flag();
            sps.scalingLists = ScalingLists::Default();
            if (sps.scalingListEnabled && reader.Flag()) // sps_scaling_list_data_present_flag
            {
                sps.scalingLists = ParseScalingListData(reader);
            }
            sps.ampEnabled = reader.Flag();
            sps.saoEnabled = reader.Flag();
            sps.pcmEnabled = reader.Flag();
            if (sps.pcmEnabled)
            {
                sps.pcmBitDepthLumaMinus1 = static_cast<uint8_t>(reader.Bits(4));
                sps.pcmBitDepthChromaMinus1 = static_cast<uint8_t>(reader.Bits(4));
                sps.log2MinPcmCbSizeMinus3 = static_cast<uint8_t>(reader.Ue(2, "invalid PCM size"));
                sps.log2DiffMaxMinPcmCbSize = static_cast<uint8_t>(reader.Ue(3, "invalid PCM size"));
                sps.pcmLoopFilterDisabled = reader.Flag();
            }
            const uint32_t setCount = reader.Ue(64, "too many reference picture sets");
            sps.shortTermRps.reserve(setCount);
            for (uint32_t i = 0; i < setCount; ++i)
            {
                sps.shortTermRps.push_back(ParseShortTermRps(reader, i, sps.shortTermRps, setCount, nullptr));
            }
            sps.longTermRefPicsPresent = reader.Flag();
            if (sps.longTermRefPicsPresent)
            {
                sps.numLongTermRefPicsSps = static_cast<uint8_t>(reader.Ue(32, "too many long-term pictures"));
                for (uint32_t i = 0; i < sps.numLongTermRefPicsSps; ++i)
                {
                    reader.Skip(size_t{sps.log2MaxPocLsb} + 1);
                }
            }
            sps.temporalMvpEnabled = reader.Flag();
            sps.strongIntraSmoothingEnabled = reader.Flag();
            const bool vuiPresent = reader.Flag();
            if (vuiPresent)
            {
                if (reader.Flag()) // aspect_ratio_info_present_flag
                {
                    if (reader.Bits(8) == 255) // aspect_ratio_idc: EXTENDED_SAR
                    {
                        reader.Skip(32);
                    }
                }
                if (reader.Flag()) // overscan_info_present_flag
                {
                    reader.Skip(1);
                }
                if (reader.Flag()) // video_signal_type_present_flag
                {
                    reader.Skip(3); // video_format
                    sps.colour.fullRange = reader.Flag();
                    if (reader.Flag()) // colour_description_present_flag
                    {
                        sps.colour.primaries = static_cast<uint16_t>(reader.Bits(8));
                        sps.colour.transfer = static_cast<uint16_t>(reader.Bits(8));
                        sps.colour.matrix = static_cast<uint16_t>(reader.Bits(8));
                    }
                }
            }
            const uint32_t minCb = 1u << sps.log2MinCbSize;
            Require(sps.width > 0 && sps.height > 0 && sps.width % minCb == 0 && sps.height % minCb == 0,
                    "invalid picture size");
            // Streams labelled above Main 10 often use none of its extensions, such as Samsung's photos
            // (range extensions profile). Read on to see; streams that cannot be read stay refused.
            if (sps.usesExtensions)
            {
                try
                {
                    sps.usesExtensions = EnablesExtensions(reader, vuiPresent, maxSubLayersMinus1);
                }
                catch (const ParseError&)
                {
                }
            }
            sps.valid = true;
            return sps;
        }

        // ITU-T H.265 7.3.2.3. Range checks that need the SPS happen in CheckPps.
        Pps ParsePps(BitReader& reader, uint32_t& id)
        {
            Pps pps;
            id = reader.Ue(63, "invalid PPS id");
            pps.spsId = static_cast<uint8_t>(reader.Ue(15, "invalid SPS id"));
            pps.dependentSliceSegmentsEnabled = reader.Flag();
            pps.outputFlagPresent = reader.Flag();
            pps.numExtraSliceHeaderBits = static_cast<uint8_t>(reader.Bits(3));
            pps.signDataHidingEnabled = reader.Flag();
            pps.cabacInitPresent = reader.Flag();
            pps.numRefIdxL0DefaultActiveMinus1 = static_cast<uint8_t>(reader.Ue(14, "invalid reference count"));
            pps.numRefIdxL1DefaultActiveMinus1 = static_cast<uint8_t>(reader.Ue(14, "invalid reference count"));
            pps.initQpMinus26 = static_cast<int8_t>(reader.Se(-62, 25, "invalid initial QP"));
            pps.constrainedIntraPred = reader.Flag();
            pps.transformSkipEnabled = reader.Flag();
            pps.cuQpDeltaEnabled = reader.Flag();
            if (pps.cuQpDeltaEnabled)
            {
                pps.diffCuQpDeltaDepth = static_cast<uint8_t>(reader.Ue(3, "invalid QP delta depth"));
            }
            pps.cbQpOffset = static_cast<int8_t>(reader.Se(-12, 12, "invalid chroma QP offset"));
            pps.crQpOffset = static_cast<int8_t>(reader.Se(-12, 12, "invalid chroma QP offset"));
            pps.sliceChromaQpOffsetsPresent = reader.Flag();
            pps.weightedPred = reader.Flag();
            pps.weightedBipred = reader.Flag();
            pps.transquantBypassEnabled = reader.Flag();
            pps.tilesEnabled = reader.Flag();
            pps.entropyCodingSyncEnabled = reader.Flag();
            if (pps.tilesEnabled)
            {
                pps.numTileColumnsMinus1 = static_cast<uint8_t>(reader.Ue(19, "too many tile columns"));
                pps.numTileRowsMinus1 = static_cast<uint8_t>(reader.Ue(21, "too many tile rows"));
                Require(pps.numTileColumnsMinus1 + pps.numTileRowsMinus1 > 0, "invalid tile layout");
                pps.uniformSpacing = reader.Flag();
                if (!pps.uniformSpacing)
                {
                    for (uint32_t i = 0; i < pps.numTileColumnsMinus1; ++i)
                    {
                        pps.columnWidthMinus1[i] = static_cast<uint16_t>(reader.Ue(1055, "invalid tile width"));
                    }
                    for (uint32_t i = 0; i < pps.numTileRowsMinus1; ++i)
                    {
                        pps.rowHeightMinus1[i] = static_cast<uint16_t>(reader.Ue(1055, "invalid tile height"));
                    }
                }
                pps.loopFilterAcrossTilesEnabled = reader.Flag();
            }
            pps.loopFilterAcrossSlicesEnabled = reader.Flag();
            if (reader.Flag()) // deblocking_filter_control_present_flag
            {
                pps.deblockingFilterOverrideEnabled = reader.Flag();
                pps.deblockingFilterDisabled = reader.Flag();
                if (!pps.deblockingFilterDisabled)
                {
                    pps.betaOffsetDiv2 = static_cast<int8_t>(reader.Se(-6, 6, "invalid deblocking offset"));
                    pps.tcOffsetDiv2 = static_cast<int8_t>(reader.Se(-6, 6, "invalid deblocking offset"));
                }
            }
            pps.scalingListDataPresent = reader.Flag();
            if (pps.scalingListDataPresent)
            {
                pps.scalingLists = ParseScalingListData(reader);
            }
            pps.listsModificationPresent = reader.Flag();
            pps.log2ParallelMergeLevelMinus2 = static_cast<uint8_t>(reader.Ue(4, "invalid merge level"));
            pps.sliceSegmentHeaderExtensionPresent = reader.Flag();
            if (reader.Flag()) // pps_extension_present_flag
            {
                const uint32_t extensions = reader.Bits(8);
                pps.usesExtensions = (extensions & 0x80) != 0; // pps_range_extension_flag
            }
            pps.valid = true;
            return pps;
        }

        void CheckPps(const Pps& pps, const Sps& sps)
        {
            const uint32_t ctbLog2 = uint32_t{sps.log2MinCbSize} + sps.log2DiffMaxMinCbSize;
            const uint32_t ctbSize = 1u << ctbLog2;
            const uint32_t widthInCtbs = (sps.width + ctbSize - 1) / ctbSize;
            const uint32_t heightInCtbs = (sps.height + ctbSize - 1) / ctbSize;
            Require(pps.initQpMinus26 >= -(26 + 6 * (sps.bitDepthLuma - 8)), "invalid initial QP");
            Require(pps.diffCuQpDeltaDepth <= sps.log2DiffMaxMinCbSize, "invalid QP delta depth");
            Require(pps.log2ParallelMergeLevelMinus2 + 2u <= ctbLog2, "invalid merge level");
            Require(pps.numTileColumnsMinus1 < widthInCtbs && pps.numTileRowsMinus1 < heightInCtbs,
                    "invalid tile layout");
            if (pps.tilesEnabled && !pps.uniformSpacing)
            {
                uint32_t columns = 0;
                for (uint32_t i = 0; i < pps.numTileColumnsMinus1; ++i)
                {
                    columns += pps.columnWidthMinus1[i] + 1u;
                }
                uint32_t rows = 0;
                for (uint32_t i = 0; i < pps.numTileRowsMinus1; ++i)
                {
                    rows += pps.rowHeightMinus1[i] + 1u;
                }
                Require(columns < widthInCtbs && rows < heightInCtbs, "invalid tile layout");
            }
        }

        bool IsVcl(uint32_t type)
        {
            return type < 32;
        }

        constexpr uint32_t kVps = 32;
        constexpr uint32_t kSps = 33;
        constexpr uint32_t kPps = 34;

        ParseResult Parse(std::span<const uint8_t> data)
        {
            std::array<std::optional<Sps>, 16> spsList;
            std::array<std::optional<Pps>, 64> ppsList;
            PictureInfo info;
            bool haveSlice = false;
            uint32_t pictureType = 0;

            size_t position = 0;
            while (position < data.size())
            {
                Require(data.size() - position >= 4, "truncated NAL length");
                const uint32_t length = (uint32_t{data[position]} << 24) | (uint32_t{data[position + 1]} << 16) |
                                        (uint32_t{data[position + 2]} << 8) | data[position + 3];
                position += 4;
                Require(length >= 2 && length <= data.size() - position, "invalid NAL length");
                const std::span<const uint8_t> nal = data.subspan(position, length);
                const size_t nalOffset = position;
                position += length;

                Require((nal[0] & 0x80) == 0, "forbidden bit set");
                const uint32_t type = (nal[0] >> 1) & 0x3F;
                const uint32_t layer = ((nal[0] & 1u) << 5) | (nal[1] >> 3);
                if (layer != 0)
                {
                    Fail("multi-layer bitstream");
                }
                if (type == kSps)
                {
                    const std::vector<uint8_t> rbsp = ToRbsp(nal.subspan(2), 4096);
                    BitReader reader(rbsp);
                    uint32_t id = 0;
                    Sps sps = ParseSps(reader, id);
                    spsList[id] = std::move(sps);
                }
                else if (type == kPps)
                {
                    const std::vector<uint8_t> rbsp = ToRbsp(nal.subspan(2), 4096);
                    BitReader reader(rbsp);
                    uint32_t id = 0;
                    Pps pps = ParsePps(reader, id);
                    ppsList[id] = std::move(pps);
                }
                else if (IsVcl(type))
                {
                    Require(type >= 16 && type <= 21, "not an intra (IRAP) picture");
                    const std::vector<uint8_t> rbsp = ToRbsp(nal.subspan(2), 512);
                    BitReader reader(rbsp);
                    const bool firstSlice = reader.Flag();
                    if (!haveSlice)
                    {
                        Require(firstSlice, "picture does not start with its first slice");
                        haveSlice = true;
                        pictureType = type;
                        reader.Skip(1); // no_output_of_prior_pics_flag
                        const uint32_t ppsId = reader.Ue(63, "invalid PPS id");
                        Require(ppsList[ppsId].has_value(), "missing PPS");
                        info.pps = *ppsList[ppsId];
                        Require(spsList[info.pps.spsId].has_value(), "missing SPS");
                        info.sps = *spsList[info.pps.spsId];
                        CheckPps(info.pps, info.sps);
                        reader.Skip(info.pps.numExtraSliceHeaderBits);
                        Require(reader.Ue() == 2, "not an intra slice");
                        if (info.pps.outputFlagPresent)
                        {
                            reader.Skip(1);
                        }
                        if (info.sps.separateColourPlane)
                        {
                            reader.Skip(2);
                        }
                        info.idr = type == 19 || type == 20;
                        if (!info.idr)
                        {
                            info.pictureOrderCount = static_cast<int32_t>(reader.Bits(info.sps.log2MaxPocLsb));
                            const auto setCount = static_cast<uint32_t>(info.sps.shortTermRps.size());
                            if (!reader.Flag()) // short_term_ref_pic_set_sps_flag
                            {
                                const size_t start = reader.Position();
                                (void)ParseShortTermRps(reader, setCount, info.sps.shortTermRps, setCount,
                                                        &info.numDeltaPocsOfRefRpsIdx);
                                info.shortTermRpsBitsInSlice = static_cast<uint16_t>(reader.Position() - start);
                            }
                            else
                            {
                                Require(setCount > 0, "missing reference picture set");
                            }
                        }
                    }
                    else
                    {
                        Require(!firstSlice, "more than one picture");
                        Require(type == pictureType, "mixed slice types");
                    }
                    info.slices.push_back({nalOffset, length});
                }
                else if (type == kVps || type >= 35)
                {
                    // VPS, access unit delimiters, SEI and the like do not matter for decoding.
                }
                else
                {
                    Fail("unexpected NAL unit");
                }
            }
            Require(haveSlice, "no picture");
            Require(info.sps.chromaFormatIdc == 1, "not 4:2:0");
            Require(info.sps.bitDepthLuma == info.sps.bitDepthChroma &&
                        (info.sps.bitDepthLuma == 8 || info.sps.bitDepthLuma == 10),
                    "bit depth other than 8 or 10");
            Require(!info.sps.usesExtensions && !info.pps.usesExtensions, "profile beyond Main 10");
            Require(!info.sps.pcmEnabled || (info.sps.pcmBitDepthLumaMinus1 < info.sps.bitDepthLuma &&
                                             info.sps.pcmBitDepthChromaMinus1 < info.sps.bitDepthChroma),
                    "invalid PCM bit depth");
            return {std::move(info), {}};
        }
    }

    ScalingLists ScalingLists::Default()
    {
        ScalingLists lists;
        for (uint32_t sizeId = 0; sizeId < 4; ++sizeId)
        {
            for (uint32_t matrixId = 0; matrixId < 6; matrixId += sizeId == 3 ? 3 : 1)
            {
                SetDefault(lists, sizeId, matrixId);
            }
        }
        return lists;
    }

    const ScalingLists* PictureInfo::EffectiveScalingLists() const noexcept
    {
        if (!sps.scalingListEnabled)
        {
            return nullptr;
        }
        return pps.scalingListDataPresent ? &pps.scalingLists : &sps.scalingLists;
    }

    ParseResult ParsePicture(std::span<const uint8_t> data)
    {
        try
        {
            return Parse(data);
        }
        catch (const ParseError& error)
        {
            return {std::nullopt, error.reason};
        }
        catch (const std::out_of_range&)
        {
            return {std::nullopt, "invalid reference"};
        }
        catch (const std::bad_alloc&)
        {
            return {std::nullopt, "out of memory"};
        }
    }

    bool IsLengthPrefixed(std::span<const uint8_t> data) noexcept
    {
        size_t position = 0;
        while (position < data.size())
        {
            if (data.size() - position < 4)
            {
                return false;
            }
            const uint32_t length = (uint32_t{data[position]} << 24) | (uint32_t{data[position + 1]} << 16) |
                                    (uint32_t{data[position + 2]} << 8) | data[position + 3];
            position += 4;
            if (length < 2 || length > data.size() - position || (data[position] & 0x80) != 0)
            {
                return false;
            }
            position += length;
        }
        return !data.empty();
    }

    std::optional<SequenceInfo> ParseSequenceInfo(std::span<const uint8_t> data) noexcept
    {
        // The NAL units, from 4-byte lengths or from start codes: the first good SPS, and whether any PPS
        // enables extensions.
        const bool annexB = !IsLengthPrefixed(data);
        std::optional<SequenceInfo> result;
        bool ppsExtensions = false;
        auto visit = [&](std::span<const uint8_t> nal) {
            if (nal.size() < 3)
            {
                return;
            }
            const uint32_t type = (nal[0] >> 1) & 0x3F;
            if (type != kPps && (type != kSps || result))
            {
                return;
            }
            try
            {
                const std::vector<uint8_t> rbsp = ToRbsp(nal.subspan(2), 4096);
                BitReader reader(rbsp);
                uint32_t id = 0;
                if (type == kPps)
                {
                    ppsExtensions = ParsePps(reader, id).usesExtensions || ppsExtensions;
                    return;
                }
                const Sps sps = ParseSps(reader, id);
                SequenceInfo info;
                info.width = sps.width - sps.cropLeft - sps.cropRight;
                info.height = sps.height - sps.cropTop - sps.cropBottom;
                info.bitDepth = sps.bitDepthLuma;
                info.chromaFormatIdc = sps.chromaFormatIdc;
                info.colour = sps.colour;
                info.usesExtensions = sps.usesExtensions;
                result = info;
            }
            catch (...)
            {
                ppsExtensions = ppsExtensions || type == kPps; // unreadable: not for the GPU
            }
        };
        size_t position = 0;
        if (annexB)
        {
            while (position + 3 <= data.size())
            {
                // Find the next start code, then the one after it.
                if (!(data[position] == 0 && data[position + 1] == 0 && data[position + 2] == 1))
                {
                    ++position;
                    continue;
                }
                const size_t start = position + 3;
                size_t end = start;
                while (end + 3 <= data.size() && !(data[end] == 0 && data[end + 1] == 0 && data[end + 2] <= 1))
                {
                    ++end;
                }
                if (end + 3 > data.size())
                {
                    end = data.size();
                }
                visit(data.subspan(start, end - start));
                position = end;
            }
        }
        else
        {
            while (data.size() - position >= 4)
            {
                const uint32_t length = (uint32_t{data[position]} << 24) | (uint32_t{data[position + 1]} << 16) |
                                        (uint32_t{data[position + 2]} << 8) | data[position + 3];
                position += 4;
                if (length > data.size() - position)
                {
                    break;
                }
                visit(data.subspan(position, length));
                position += length;
            }
        }
        if (result)
        {
            result->usesExtensions = result->usesExtensions || ppsExtensions;
        }
        return result;
    }
}
