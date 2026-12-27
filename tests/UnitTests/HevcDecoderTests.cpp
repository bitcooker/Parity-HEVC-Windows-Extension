// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <windows.h>

#include <d3d11.h>
#include <mfapi.h>
#include <mferror.h>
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

#pragma comment(lib, "d3d11.lib")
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

    // MPEG transport streams deliver the stream in pieces cut anywhere, the time only with the piece in
    // which a picture starts.
    TEST(HevcStreamDecoder, ReassemblesPicturesFromPieces)
    {
        const std::vector<uint8_t> stream = ReadTestFile(L"video-8bit.hevc");
        std::vector<size_t> pictureStarts;
        size_t position = 0;
        for (const auto& unit : SplitAccessUnits(stream))
        {
            pictureStarts.push_back(position);
            position += unit.size();
        }
        for (const size_t piece : {size_t{1}, size_t{7}, size_t{100}, stream.size()})
        {
            SCOPED_TRACE(piece);
            parity::hevc::StreamDecoder decoder(2, {});
            std::vector<int> lumas;
            std::vector<int64_t> times;
            auto collect = [&] {
                while (auto frame = decoder.NextFrame())
                {
                    lumas.push_back(frame->planes[0][frame->strides[0] * 20 + 30]);
                    times.push_back(frame->timestamp);
                }
            };
            for (size_t i = 0; i < stream.size(); i += piece)
            {
                // The time of the first picture that starts in the piece, if one does.
                std::optional<int64_t> time;
                for (size_t n = 0; n < pictureStarts.size() && !time; ++n)
                {
                    if (pictureStarts[n] >= i && pictureStarts[n] < i + piece)
                    {
                        time = static_cast<int64_t>(n) * 100;
                    }
                }
                ASSERT_TRUE(decoder.PushStream(std::span(stream).subspan(i, std::min(piece, stream.size() - i)), time));
                collect();
            }
            decoder.Drain();
            collect();
            ExpectFrameOrder(lumas);
            // Each picture keeps its time through reordering; pieces holding several starts time the first.
            ASSERT_EQ(times.size(), static_cast<size_t>(kFrames8));
            if (piece < 8)
            {
                std::ranges::sort(times);
                for (size_t n = 0; n < times.size(); ++n)
                {
                    EXPECT_EQ(times[n], static_cast<int64_t>(n) * 100);
                }
            }
        }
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

    // Each picture's samples as planar Y, Cb, Cr values, whatever the layout they were decoded to.
    std::vector<std::vector<uint8_t>> Samples(parity::hevc::StreamDecoder& decoder)
    {
        std::vector<std::vector<uint8_t>> pictures;
        while (auto frame = decoder.NextFrame())
        {
            std::vector<uint8_t> samples;
            for (uint32_t y = 0; y < frame->height; ++y)
            {
                const uint8_t* row = frame->planes[0] + frame->strides[0] * y;
                samples.insert(samples.end(), row, row + frame->width);
            }
            const uint32_t step = frame->interleavedChroma ? 2 : 1;
            for (int c = 1; c <= 2; ++c)
            {
                const uint8_t* plane = frame->interleavedChroma ? frame->planes[1] + c - 1 : frame->planes[c];
                const size_t stride = frame->strides[frame->interleavedChroma ? 1 : c];
                for (uint32_t y = 0; y < frame->chromaHeight; ++y)
                {
                    for (uint32_t x = 0; x < frame->chromaWidth; ++x)
                    {
                        samples.push_back(plane[stride * y + step * x]);
                    }
                }
            }
            pictures.push_back(std::move(samples));
        }
        return pictures;
    }

    TEST(HevcStreamDecoder, DecodesTheSameOnTheGpu)
    {
        const std::vector<uint8_t> stream = ReadTestFile(L"video-hd.hevc");
        ASSERT_FALSE(stream.empty());
        parity::hevc::StreamDecoder gpu(4, {}, true);
        parity::hevc::StreamDecoder software(4, {});
        std::vector<std::vector<uint8_t>> expected;
        std::vector<std::vector<uint8_t>> actual;
        for (auto* decoder : {&gpu, &software})
        {
            ASSERT_TRUE(decoder->Push(stream, 0));
            decoder->Drain();
            (decoder == &gpu ? actual : expected) = Samples(*decoder);
        }
        if (!gpu.UsesHardware())
        {
            GTEST_SKIP() << "no GPU with HEVC decoding";
        }
        ASSERT_EQ(expected.size(), 10u);
        EXPECT_TRUE(actual == expected);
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

    // Decodes a video with ParityHevc.dll's decoder, driven directly: Media Foundation's source reader only
    // reads the compressed samples. Decoding through the source reader instead would use whichever HEVC
    // decoder Media Foundation prefers on the machine (GitHub's Windows runners have their own).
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
        }

        void TearDown() override
        {
            factory_.Reset();
            (void)MFShutdown();
        }

        struct Frame
        {
            LONGLONG time;
            uint32_t luma;   // a sample from the middle of the picture
            uint32_t chroma; // the first Cb sample
        };

        // Sets the first output type of 'subtype' the decoder offers.
        static void SetOutput(IMFTransform* decoder, const GUID& subtype)
        {
            for (DWORD index = 0;; ++index)
            {
                ComPtr<IMFMediaType> type;
                const HRESULT hr = decoder->GetOutputAvailableType(0, index, &type);
                ASSERT_HRESULT_SUCCEEDED(hr) << "no output type for the subtype";
                GUID offered{};
                type->GetGUID(MF_MT_SUBTYPE, &offered);
                if (offered == subtype)
                {
                    ASSERT_HRESULT_SUCCEEDED(decoder->SetOutputType(0, type.Get(), 0));
                    return;
                }
            }
        }

        // Takes every picture the decoder has ready.
        void Collect(IMFTransform* decoder, const GUID& subtype, std::vector<Frame>& frames)
        {
            for (;;)
            {
                MFT_OUTPUT_DATA_BUFFER output{};
                DWORD status = 0;
                const HRESULT hr = decoder->ProcessOutput(0, 1, &output, &status);
                if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                {
                    return;
                }
                if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
                {
                    SetOutput(decoder, subtype);
                    continue;
                }
                ASSERT_HRESULT_SUCCEEDED(hr);
                ComPtr<IMFSample> sample;
                sample.Attach(output.pSample);
                ASSERT_TRUE(sample) << "the decoder provides its samples";
                ComPtr<IMFMediaType> type;
                ASSERT_HRESULT_SUCCEEDED(decoder->GetOutputCurrentType(0, &type));
                UINT32 width = 0;
                UINT32 height = 0;
                MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height);
                LONGLONG time = 0;
                sample->GetSampleTime(&time);
                ComPtr<IMFMediaBuffer> buffer;
                ASSERT_HRESULT_SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer));
                BYTE* data = nullptr;
                DWORD length = 0;
                buffer->Lock(&data, nullptr, &length);
                const size_t bytes = subtype == MFVideoFormat_P010 ? 2 : 1;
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
        }

        // Decodes every frame of 'name' as 'subtype' (NV12 or P010) and returns the output frame size.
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
            constexpr auto kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
            ComPtr<IMFMediaType> native;
            EXPECT_HRESULT_SUCCEEDED(reader->GetNativeMediaType(kStream, 0, &native));
            EXPECT_HRESULT_SUCCEEDED(reader->SetCurrentMediaType(kStream, nullptr, native.Get()));

            ComPtr<IMFTransform> decoder;
            EXPECT_HRESULT_SUCCEEDED(factory_->CreateInstance(nullptr, IID_PPV_ARGS(&decoder)));
            if (!decoder)
            {
                return frames;
            }
            EXPECT_HRESULT_SUCCEEDED(decoder->SetInputType(0, native.Get(), 0));
            SetOutput(decoder.Get(), subtype);
            EXPECT_HRESULT_SUCCEEDED(decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0));
            for (;;)
            {
                DWORD flags = 0;
                LONGLONG time = 0;
                ComPtr<IMFSample> sample;
                const HRESULT hr = reader->ReadSample(kStream, 0, nullptr, &flags, &time, &sample);
                EXPECT_HRESULT_SUCCEEDED(hr);
                if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
                {
                    break;
                }
                if (!sample)
                {
                    continue;
                }
                HRESULT input = decoder->ProcessInput(0, sample.Get(), 0);
                if (input == MF_E_NOTACCEPTING)
                {
                    Collect(decoder.Get(), subtype, frames);
                    input = decoder->ProcessInput(0, sample.Get(), 0);
                }
                EXPECT_HRESULT_SUCCEEDED(input);
                Collect(decoder.Get(), subtype, frames);
            }
            EXPECT_HRESULT_SUCCEEDED(decoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0));
            Collect(decoder.Get(), subtype, frames);
            ComPtr<IMFMediaType> current;
            EXPECT_HRESULT_SUCCEEDED(decoder->GetOutputCurrentType(0, &current));
            if (current)
            {
                MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &width, &height);
            }
            return frames;
        }
        wil::unique_hmodule module_;
        ComPtr<IClassFactory> factory_;
    };

    // With the pipeline's Direct3D 11 device, pictures stay on the GPU, as textures.
    TEST_F(HevcDecoderMft, DecodesToTexturesOnThePipelinesDevice)
    {
        const auto createDevice = [] {
            ComPtr<ID3D11Device> device;
            (void)D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                                    nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr);
            return device;
        };
        const ComPtr<ID3D11Device> device = createDevice();
        ComPtr<ID3D11VideoDevice> video;
        if (!device || FAILED(device.As(&video)))
        {
            GTEST_SKIP() << "no GPU that decodes video";
        }
        UINT token = 0;
        ComPtr<IMFDXGIDeviceManager> manager;
        ASSERT_HRESULT_SUCCEEDED(MFCreateDXGIDeviceManager(&token, &manager));
        ASSERT_HRESULT_SUCCEEDED(manager->ResetDevice(device.Get(), token));
        const std::vector<uint8_t> stream = ReadTestFile(L"video-hd.hevc");

        // A decoder to NV12, on 'pipeline''s device or without one.
        const auto create = [&](IUnknown* pipeline) {
            ComPtr<IMFTransform> decoder;
            EXPECT_HRESULT_SUCCEEDED(factory_->CreateInstance(nullptr, IID_PPV_ARGS(&decoder)));
            if (pipeline != nullptr)
            {
                EXPECT_HRESULT_SUCCEEDED(decoder->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                                                 reinterpret_cast<ULONG_PTR>(pipeline)));
            }
            ComPtr<IMFMediaType> input;
            EXPECT_HRESULT_SUCCEEDED(MFCreateMediaType(&input));
            input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_HEVC_ES);
            MFSetAttributeSize(input.Get(), MF_MT_FRAME_SIZE, 1280, 834);
            EXPECT_HRESULT_SUCCEEDED(decoder->SetInputType(0, input.Get(), 0));
            SetOutput(decoder.Get(), MFVideoFormat_NV12);
            return decoder;
        };
        // Decodes the whole stream, pushed as one sample; the output samples are kept in 'held', if given.
        const auto decode = [&](IMFTransform* decoder, bool textures, std::vector<ComPtr<IMFSample>>* held) {
            std::vector<std::vector<uint8_t>> pictures;
            const auto collect = [&] {
                for (;;)
                {
                    MFT_OUTPUT_DATA_BUFFER output{};
                    DWORD status = 0;
                    const HRESULT hr = decoder->ProcessOutput(0, 1, &output, &status);
                    if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                    {
                        return;
                    }
                    ASSERT_HRESULT_SUCCEEDED(hr);
                    ComPtr<IMFSample> sample;
                    sample.Attach(output.pSample);
                    ComPtr<IMFMediaBuffer> buffer;
                    ASSERT_HRESULT_SUCCEEDED(sample->GetBufferByIndex(0, &buffer));
                    ComPtr<IMFDXGIBuffer> texture;
                    EXPECT_EQ(SUCCEEDED(buffer.As(&texture)), textures);
                    ASSERT_HRESULT_SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer));
                    BYTE* data = nullptr;
                    DWORD length = 0;
                    ASSERT_HRESULT_SUCCEEDED(buffer->Lock(&data, nullptr, &length));
                    pictures.emplace_back(data, data + length);
                    buffer->Unlock();
                    if (held != nullptr)
                    {
                        held->push_back(std::move(sample));
                    }
                }
            };
            ComPtr<IMFMediaBuffer> buffer;
            EXPECT_HRESULT_SUCCEEDED(MFCreateMemoryBuffer(static_cast<DWORD>(stream.size()), &buffer));
            BYTE* data = nullptr;
            buffer->Lock(&data, nullptr, nullptr);
            std::memcpy(data, stream.data(), stream.size());
            buffer->Unlock();
            buffer->SetCurrentLength(static_cast<DWORD>(stream.size()));
            ComPtr<IMFSample> sample;
            EXPECT_HRESULT_SUCCEEDED(MFCreateSample(&sample));
            sample->AddBuffer(buffer.Get());
            EXPECT_HRESULT_SUCCEEDED(decoder->ProcessInput(0, sample.Get(), 0));
            collect();
            EXPECT_HRESULT_SUCCEEDED(decoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0));
            collect();
            EXPECT_HRESULT_SUCCEEDED(decoder->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0));
            return pictures;
        };

        const ComPtr<IMFTransform> onDevice = create(manager.Get());
        const ComPtr<IMFTransform> inMemory = create(nullptr);
        const auto memory = decode(inMemory.Get(), false, nullptr);
        ASSERT_EQ(memory.size(), 10u);
        EXPECT_EQ(memory[0].size(), 1280u * 834u * 3u / 2u);
        EXPECT_TRUE(decode(onDevice.Get(), true, nullptr) == memory);

        // A player that keeps every picture, far more than players usually hold.
        std::vector<ComPtr<IMFSample>> held;
        for (int i = 0; i < 6; ++i)
        {
            EXPECT_TRUE(decode(onDevice.Get(), true, &held) == memory) << "pass " << i;
        }
        EXPECT_EQ(held.size(), 60u);

        // The pipeline replaces its device, as after a driver reset.
        const ComPtr<ID3D11Device> replacement = createDevice();
        ASSERT_TRUE(replacement);
        ASSERT_HRESULT_SUCCEEDED(manager->ResetDevice(replacement.Get(), token));
        EXPECT_TRUE(decode(onDevice.Get(), true, nullptr) == memory);
    }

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
