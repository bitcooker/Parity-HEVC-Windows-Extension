#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

#include <gtest/gtest.h>
#include <wil/resource.h>

#include "Common/HevcBitstream.h"
#include "Common/HevcStreamDecoder.h"
#include "HevcDecoderMft/Guids.h"
#include "TestData.h"

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

using Microsoft::WRL::ComPtr;
using namespace parity::test;

namespace
{
    // The test videos: frame N is flat grey at luma 16 + 20 N (8-bit) or 64 + 80 N (10-bit).
    constexpr int kFrames8 = 10;
    constexpr int kFrames10 = 8;

    TEST(HevcStreamDecoder, DecodesInDisplayOrderWithExactSamples)
    {
        const std::vector<uint8_t> stream = ReadTestFile(L"video-8bit.hevc");
        ASSERT_FALSE(stream.empty());
        parity::hevc::StreamDecoder decoder(2, {});
        ASSERT_TRUE(decoder.Push(stream, 0));
        decoder.Drain();
        int index = 0;
        while (auto frame = decoder.NextFrame())
        {
            ASSERT_EQ(frame->width, 64u);
            ASSERT_EQ(frame->height, 48u);
            EXPECT_EQ(frame->bitDepth, 8);
            EXPECT_EQ(frame->chroma, 1);
            EXPECT_EQ(frame->planes[0][frame->strides[0] * 20 + 30], 16 + 20 * index) << "frame " << index;
            EXPECT_EQ(frame->planes[1][0], 128);
            ++index;
        }
        EXPECT_EQ(index, kFrames8);
    }

    // Splits an Annex B stream into access units: a new one starts at a VCL NAL unit with
    // first_slice_segment_in_pic_flag, or at parameter sets / SEI after VCL data.
    std::vector<std::vector<uint8_t>> SplitAccessUnits(const std::vector<uint8_t>& stream)
    {
        std::vector<size_t> starts;
        for (size_t i = 0; i + 3 < stream.size(); ++i)
        {
            if (stream[i] == 0 && stream[i + 1] == 0 && stream[i + 2] == 1)
            {
                starts.push_back(i >= 1 && stream[i - 1] == 0 ? i - 1 : i);
                i += 2;
            }
        }
        std::vector<std::vector<uint8_t>> units;
        bool sawVcl = false;
        size_t unitStart = 0;
        for (size_t s = 0; s < starts.size(); ++s)
        {
            const size_t header = stream[starts[s] + 2] == 1 ? starts[s] + 3 : starts[s] + 4;
            const int type = (stream[header] >> 1) & 0x3F;
            const bool vcl = type < 32;
            const bool firstSlice = vcl && (stream[header + 2] & 0x80) != 0;
            if (sawVcl && (firstSlice || !vcl))
            {
                units.emplace_back(stream.begin() + unitStart, stream.begin() + starts[s]);
                unitStart = starts[s];
                sawVcl = false;
            }
            sawVcl = sawVcl || vcl;
        }
        units.emplace_back(stream.begin() + unitStart, stream.end());
        return units;
    }

    // Pushes the access units one by one, as Media Foundation does, drains, and returns the luma of
    // every picture in output order.
    std::vector<int> DecodeUnits(parity::hevc::StreamDecoder& decoder, const std::vector<std::vector<uint8_t>>& units)
    {
        std::vector<int> lumas;
        auto collect = [&] {
            while (auto frame = decoder.NextFrame())
            {
                lumas.push_back(frame->planes[0][frame->strides[0] * 20 + 30]);
            }
        };
        for (size_t i = 0; i < units.size(); ++i)
        {
            EXPECT_TRUE(decoder.Push(units[i], static_cast<int64_t>(i) * 100));
            collect();
        }
        decoder.Drain();
        collect();
        return lumas;
    }

    void ExpectFrameOrder(const std::vector<int>& lumas)
    {
        ASSERT_EQ(lumas.size(), static_cast<size_t>(kFrames8));
        for (size_t i = 0; i < lumas.size(); ++i)
        {
            EXPECT_EQ(lumas[i], 16 + 20 * static_cast<int>(i)) << "frame " << i;
        }
    }

    TEST(HevcStreamDecoder, DecodesAccessUnitsPushedOneByOne)
    {
        const auto units = SplitAccessUnits(ReadTestFile(L"video-8bit.hevc"));
        ASSERT_EQ(units.size(), static_cast<size_t>(kFrames8));
        parity::hevc::StreamDecoder decoder(2, {});
        ExpectFrameOrder(DecodeUnits(decoder, units));
    }

    // A drain must not leave the decoder outputting in decoding order afterwards.
    TEST(HevcStreamDecoder, ReordersAgainAfterADrain)
    {
        const auto units = SplitAccessUnits(ReadTestFile(L"video-8bit.hevc"));
        parity::hevc::StreamDecoder decoder(2, {});
        ExpectFrameOrder(DecodeUnits(decoder, units));
        ExpectFrameOrder(DecodeUnits(decoder, units));
    }

    TEST(HevcStreamDecoder, DecodesLengthPrefixedNalUnits)
    {
        std::vector<std::vector<uint8_t>> units;
        for (const auto& unit : SplitAccessUnits(ReadTestFile(L"video-8bit.hevc")))
        {
            // Annex B to 4-byte lengths.
            std::vector<size_t> starts;
            for (size_t i = 0; i + 2 < unit.size(); ++i)
            {
                if (unit[i] == 0 && unit[i + 1] == 0 && unit[i + 2] == 1)
                {
                    starts.push_back(i + 3);
                    i += 2;
                }
            }
            std::vector<uint8_t> converted;
            for (size_t s = 0; s < starts.size(); ++s)
            {
                size_t end = s + 1 < starts.size() ? starts[s + 1] - 3 : unit.size();
                while (end > starts[s] && unit[end - 1] == 0)
                {
                    --end; // the zero of a 4-byte start code
                }
                const auto length = static_cast<uint32_t>(end - starts[s]);
                converted.insert(converted.end(), {uint8_t(length >> 24), uint8_t(length >> 16), uint8_t(length >> 8),
                                                   uint8_t(length)});
                converted.insert(converted.end(), unit.begin() + starts[s], unit.begin() + end);
            }
            units.push_back(std::move(converted));
        }
        parity::hevc::StreamDecoder decoder(2, {});
        ExpectFrameOrder(DecodeUnits(decoder, units));
    }

    TEST(HevcStreamDecoder, TellsLengthsFromStartCodes)
    {
        // A 260-byte NAL unit: its length reads 00 00 01 04, like a start code.
        std::vector<uint8_t> prefixed{0, 0, 1, 4, 0x40, 0x01};
        prefixed.resize(4 + 260, 0xAA);
        EXPECT_TRUE(parity::hevc::IsLengthPrefixed(prefixed));
        EXPECT_FALSE(parity::hevc::IsLengthPrefixed(ReadTestFile(L"video-8bit.hevc")));
        const std::vector<uint8_t> truncated(prefixed.begin(), prefixed.end() - 1);
        EXPECT_FALSE(parity::hevc::IsLengthPrefixed(truncated));
    }

    TEST(HevcStreamDecoder, KeepsAtMostAFewPicturesWaiting)
    {
        parity::hevc::StreamDecoder decoder(2, {});
        ASSERT_TRUE(decoder.Push(ReadTestFile(L"video-8bit.hevc"), 0));
        decoder.Drain();
        EXPECT_TRUE(decoder.Busy());
        int count = 0;
        while (decoder.NextFrame())
        {
            ++count;
        }
        EXPECT_EQ(count, kFrames8);
        EXPECT_FALSE(decoder.Busy());
    }

    TEST(HevcStreamDecoder, ReadsTheSequenceParameters)
    {
        const auto info = parity::hevc::ParseSequenceInfo(ReadTestFile(L"video-8bit.hevc"));
        ASSERT_TRUE(info);
        EXPECT_EQ(info->width, 64u);
        EXPECT_EQ(info->height, 48u);
        EXPECT_EQ(info->bitDepth, 8);
        EXPECT_EQ(info->chromaFormatIdc, 1);
    }

    // Registers ParityHevc.dll's decoder in this process only and reads a video through Media
    // Foundation's source reader, which picks local decoders first.
    class HevcDecoderMft : public testing::Test
    {
    protected:
        void SetUp() override
        {
            ASSERT_HRESULT_SUCCEEDED(MFStartup(MF_VERSION));
            const auto path = TestDataPath(L"..\\ParityHevc.dll");
            module_.reset(LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH));
            ASSERT_TRUE(module_) << "ParityHevc.dll not found next to the tests";
            const auto getClassObject = reinterpret_cast<decltype(&DllGetClassObject)>(
                GetProcAddress(module_.get(), "DllGetClassObject"));
            ASSERT_NE(getClassObject, nullptr);
            ASSERT_HRESULT_SUCCEEDED(
                getClassObject(parity::mft::CLSID_ParityHevcDecoder, IID_PPV_ARGS(&factory_)));
            MFT_REGISTER_TYPE_INFO input{MFMediaType_Video, MFVideoFormat_HEVC};
            MFT_REGISTER_TYPE_INFO outputs[] = {{MFMediaType_Video, MFVideoFormat_NV12},
                                                {MFMediaType_Video, MFVideoFormat_P010}};
            ASSERT_HRESULT_SUCCEEDED(MFTRegisterLocal(factory_.Get(), MFT_CATEGORY_VIDEO_DECODER,
                                                      L"Parity HEVC (test)", 0, 1, &input, 2, outputs));
        }

        void TearDown() override
        {
            if (factory_)
            {
                (void)MFTUnregisterLocal(factory_.Get());
            }
            factory_.Reset();
            (void)MFShutdown();
        }

        struct Frame
        {
            LONGLONG time;
            uint32_t luma;   // a sample from the middle of the picture
            uint32_t chroma; // the first Cb sample
        };

        // Reads every frame of 'name' as 'subtype' (NV12 or P010) and returns the frame size.
        std::vector<Frame> Read(const wchar_t* name, const GUID& subtype, UINT32& width, UINT32& height)
        {
            std::vector<Frame> frames;
            ComPtr<IMFSourceReader> reader;
            const auto path = TestDataPath(name);
            EXPECT_HRESULT_SUCCEEDED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader));
            if (!reader)
            {
                return frames;
            }
            ComPtr<IMFMediaType> type;
            EXPECT_HRESULT_SUCCEEDED(MFCreateMediaType(&type));
            type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            type->SetGUID(MF_MT_SUBTYPE, subtype);
            const HRESULT set =
                reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, type.Get());
            EXPECT_HRESULT_SUCCEEDED(set) << "no decoder for the stream";
            if (FAILED(set))
            {
                return frames;
            }
            ComPtr<IMFMediaType> current;
            EXPECT_HRESULT_SUCCEEDED(
                reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &current));
            MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &width, &height);
            const bool wide = subtype == MFVideoFormat_P010;
            for (;;)
            {
                DWORD flags = 0;
                LONGLONG time = 0;
                ComPtr<IMFSample> sample;
                const HRESULT hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0,
                                                      nullptr, &flags, &time, &sample);
                EXPECT_HRESULT_SUCCEEDED(hr);
                if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
                {
                    break;
                }
                if (!sample)
                {
                    continue;
                }
                ComPtr<IMFMediaBuffer> buffer;
                EXPECT_HRESULT_SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer));
                BYTE* data = nullptr;
                DWORD length = 0;
                buffer->Lock(&data, nullptr, &length);
                const size_t bytes = wide ? 2 : 1;
                const size_t pitch = width * bytes;
                auto read = [&](size_t offset) -> uint32_t {
                    if (offset + bytes > length)
                    {
                        return 0xFFFFFFFF;
                    }
                    uint16_t value = 0;
                    std::memcpy(&value, data + offset, bytes);
                    return value;
                };
                frames.push_back({time, read(pitch * (height / 2) + bytes * (width / 2)), read(pitch * height)});
                buffer->Unlock();
            }
            return frames;
        }

        wil::unique_hmodule module_;
        ComPtr<IClassFactory> factory_;
    };

    TEST_F(HevcDecoderMft, DecodesEightBitVideoToNv12)
    {
        UINT32 width = 0;
        UINT32 height = 0;
        const auto frames = Read(L"video-8bit.mp4", MFVideoFormat_NV12, width, height);
        EXPECT_EQ(width, 64u);
        EXPECT_EQ(height, 48u);
        ASSERT_EQ(frames.size(), static_cast<size_t>(kFrames8));
        for (size_t i = 0; i < frames.size(); ++i)
        {
            EXPECT_EQ(frames[i].luma, 16 + 20 * i) << "frame " << i;
            EXPECT_EQ(frames[i].chroma, 128u);
            if (i > 0)
            {
                EXPECT_GT(frames[i].time, frames[i - 1].time);
            }
        }
    }

    TEST_F(HevcDecoderMft, DecodesTenBitVideoToP010WithCropping)
    {
        UINT32 width = 0;
        UINT32 height = 0;
        const auto frames = Read(L"video-10bit.mp4", MFVideoFormat_P010, width, height);
        // 66 x 50 is coded as 72 x 56 and cropped.
        EXPECT_EQ(width, 66u);
        EXPECT_EQ(height, 50u);
        ASSERT_EQ(frames.size(), static_cast<size_t>(kFrames10));
        for (size_t i = 0; i < frames.size(); ++i)
        {
            EXPECT_EQ(frames[i].luma, (64 + 80 * i) << 6) << "frame " << i;
            EXPECT_EQ(frames[i].chroma, 512u << 6);
        }
    }

    TEST_F(HevcDecoderMft, ConvertsTenBitVideoToNv12)
    {
        UINT32 width = 0;
        UINT32 height = 0;
        const auto frames = Read(L"video-10bit.mp4", MFVideoFormat_NV12, width, height);
        ASSERT_EQ(frames.size(), static_cast<size_t>(kFrames10));
        for (size_t i = 0; i < frames.size(); ++i)
        {
            EXPECT_EQ(frames[i].luma, (64 + 80 * i) >> 2) << "frame " << i;
        }
    }
}
