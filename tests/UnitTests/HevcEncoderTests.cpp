// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include <windows.h>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <codecapi.h>
#include <icodecapi.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <gtest/gtest.h>
#include <wil/resource.h>

#include "Common/HevcBitstream.h"
#include "Common/HevcStreamDecoder.h"
#include "HevcDecoderMft/Guids.h"
#include "TestData.h"

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")

using Microsoft::WRL::ComPtr;
using namespace parity::test;

namespace
{
    // Drives ParityHevc.dll's encoder the way Windows' HEIF encoder does: output type, then input type
    // (full range, as it sends), one picture, a drain.
    class HevcEncoderMft : public testing::Test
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
            ComPtr<IClassFactory> factory;
            ASSERT_HRESULT_SUCCEEDED(getClassObject(parity::mft::CLSID_ParityHevcEncoder, IID_PPV_ARGS(&factory)));
            ASSERT_HRESULT_SUCCEEDED(factory->CreateInstance(nullptr, IID_PPV_ARGS(&encoder_)));
        }

        void TearDown() override
        {
            encoder_.Reset();
            (void)MFShutdown();
        }

        void SetTypes(const GUID& subtype, UINT32 width, UINT32 height)
        {
            ComPtr<IMFMediaType> output;
            ASSERT_HRESULT_SUCCEEDED(MFCreateMediaType(&output));
            output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_HEVC);
            MFSetAttributeSize(output.Get(), MF_MT_FRAME_SIZE, width, height);
            ASSERT_HRESULT_SUCCEEDED(encoder_->SetOutputType(0, output.Get(), 0));
            ComPtr<IMFMediaType> input;
            ASSERT_HRESULT_SUCCEEDED(MFCreateMediaType(&input));
            input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            input->SetGUID(MF_MT_SUBTYPE, subtype);
            MFSetAttributeSize(input.Get(), MF_MT_FRAME_SIZE, width, height);
            input->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255);
            input->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601);
            ASSERT_HRESULT_SUCCEEDED(encoder_->SetInputType(0, input.Get(), 0));
        }

        struct Coded
        {
            std::vector<uint8_t> bytes;
            bool keyFrame = false;
        };

        // Encodes the pictures in 'buffers' (sample times 1000, 2000, ...) and returns one entry per output
        // sample.
        std::vector<Coded> Encode(const std::vector<ComPtr<IMFMediaBuffer>>& buffers)
        {
            std::vector<Coded> coded;
            EXPECT_HRESULT_SUCCEEDED(encoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0));
            LONGLONG time = 1000;
            for (const auto& buffer : buffers)
            {
                ComPtr<IMFSample> sample;
                EXPECT_HRESULT_SUCCEEDED(MFCreateSample(&sample));
                sample->AddBuffer(buffer.Get());
                sample->SetSampleTime(time);
                sample->SetSampleDuration(333);
                time += 1000;
                EXPECT_HRESULT_SUCCEEDED(encoder_->ProcessInput(0, sample.Get(), 0));
                Collect(coded);
            }
            EXPECT_HRESULT_SUCCEEDED(encoder_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0));
            Collect(coded);
            return coded;
        }

        // Encodes one picture and returns its coded bytes.
        std::vector<uint8_t> EncodeOne(IMFMediaBuffer* buffer)
        {
            const auto coded = Encode({buffer});
            EXPECT_EQ(coded.size(), 1u);
            return coded.empty() ? std::vector<uint8_t>{} : coded[0].bytes;
        }

        void Collect(std::vector<Coded>& coded)
        {
            for (;;)
            {
                MFT_OUTPUT_DATA_BUFFER output = {};
                DWORD status = 0;
                const HRESULT hr = encoder_->ProcessOutput(0, 1, &output, &status);
                if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                {
                    break;
                }
                EXPECT_HRESULT_SUCCEEDED(hr);
                if (FAILED(hr))
                {
                    break;
                }
                ComPtr<IMFSample> result;
                result.Attach(output.pSample);
                LONGLONG time = 0;
                result->GetSampleTime(&time);
                EXPECT_EQ(time, 1000 * static_cast<LONGLONG>(coded.size() + 1));
                Coded entry;
                entry.keyFrame = MFGetAttributeUINT32(result.Get(), MFSampleExtension_CleanPoint, 0) != 0;
                ComPtr<IMFMediaBuffer> data;
                result->ConvertToContiguousBuffer(&data);
                BYTE* bytes = nullptr;
                DWORD length = 0;
                data->Lock(&bytes, nullptr, &length);
                entry.bytes.assign(bytes, bytes + length);
                data->Unlock();
                coded.push_back(std::move(entry));
            }
        }

        void SetSetting(const GUID& api, uint32_t value)
        {
            ComPtr<ICodecAPI> codec;
            ASSERT_HRESULT_SUCCEEDED(encoder_.As(&codec));
            VARIANT setting;
            VariantInit(&setting);
            setting.vt = VT_UI4;
            setting.ulVal = value;
            ASSERT_HRESULT_SUCCEEDED(codec->SetValue(&api, &setting));
        }

        wil::unique_hmodule module_;
        ComPtr<IMFTransform> encoder_;
    };

    // A picture with a diagonal luma ramp and flat chroma.
    constexpr uint8_t kCb = 90;
    constexpr uint8_t kCr = 170;

    uint8_t Luma(uint32_t x, uint32_t y)
    {
        return static_cast<uint8_t>(16 + x + y);
    }

    // Decodes 'coded' and checks it against the test picture.
    void ExpectPicture(const std::vector<uint8_t>& coded, uint32_t width, uint32_t height)
    {
        ASSERT_FALSE(coded.empty());
        const auto info = parity::hevc::ParseSequenceInfo(coded);
        ASSERT_TRUE(info.has_value()) << "no parameter sets in the output";
        EXPECT_EQ(info->width, width);
        EXPECT_EQ(info->height, height);
        EXPECT_TRUE(info->colour.fullRange);
        EXPECT_EQ(info->colour.matrix, 1) << "full range is signalled as BT.709";

        parity::hevc::StreamDecoder decoder(0, {});
        ASSERT_TRUE(decoder.Push(coded, 0));
        decoder.Drain();
        const auto frame = decoder.NextFrame();
        ASSERT_TRUE(frame.has_value());
        ASSERT_EQ(frame->width, width);
        ASSERT_EQ(frame->height, height);
        int worst = 0;
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                worst = std::max(worst, std::abs(int{frame->planes[0][frame->strides[0] * y + x]} - Luma(x, y)));
            }
        }
        EXPECT_LE(worst, 6) << "luma differs from the source";
        EXPECT_NEAR(frame->planes[1][frame->strides[1] * (height / 4) + width / 4], kCb, 2);
        EXPECT_NEAR(frame->planes[2][frame->strides[2] * (height / 4) + width / 4], kCr, 2);
    }

    TEST_F(HevcEncoderMft, EncodesNv12WithAWiderPitch)
    {
        constexpr UINT32 width = 96;
        constexpr UINT32 height = 64;
        SetTypes(MFVideoFormat_NV12, width, height);
        constexpr LONG pitch = 128; // rows padded, as Windows' HEIF encoder sends small pictures
        ComPtr<IMFMediaBuffer> buffer;
        ASSERT_HRESULT_SUCCEEDED(MFCreateMemoryBuffer(pitch * height * 3 / 2, &buffer));
        BYTE* data = nullptr;
        buffer->Lock(&data, nullptr, nullptr);
        std::memset(data, 0, pitch * height * 3 / 2);
        for (UINT32 y = 0; y < height; ++y)
        {
            for (UINT32 x = 0; x < width; ++x)
            {
                data[y * pitch + x] = Luma(x, y);
            }
        }
        for (UINT32 y = 0; y < height / 2; ++y)
        {
            for (UINT32 x = 0; x < width / 2; ++x)
            {
                data[pitch * height + y * pitch + 2 * x] = kCb;
                data[pitch * height + y * pitch + 2 * x + 1] = kCr;
            }
        }
        buffer->Unlock();
        buffer->SetCurrentLength(pitch * height * 3 / 2);
        // A plain memory buffer has no pitch of its own: the type's default stride gives it.
        ComPtr<IMFMediaType> input;
        ASSERT_HRESULT_SUCCEEDED(encoder_->GetInputCurrentType(0, &input));
        input->SetUINT32(MF_MT_DEFAULT_STRIDE, pitch);
        ASSERT_HRESULT_SUCCEEDED(encoder_->SetInputType(0, input.Get(), 0));
        ExpectPicture(EncodeOne(buffer.Get()), width, height);
    }

    ComPtr<IMFMediaBuffer> MakeI420(UINT32 width, UINT32 height)
    {
        ComPtr<IMFMediaBuffer> buffer;
        EXPECT_HRESULT_SUCCEEDED(MFCreateMemoryBuffer(width * height * 3 / 2, &buffer));
        BYTE* data = nullptr;
        buffer->Lock(&data, nullptr, nullptr);
        for (UINT32 y = 0; y < height; ++y)
        {
            for (UINT32 x = 0; x < width; ++x)
            {
                data[y * width + x] = Luma(x, y);
            }
        }
        std::memset(data + width * height, kCb, width * height / 4);
        std::memset(data + width * height * 5 / 4, kCr, width * height / 4);
        buffer->Unlock();
        buffer->SetCurrentLength(width * height * 3 / 2);
        return buffer;
    }

    TEST_F(HevcEncoderMft, EncodesI420)
    {
        SetTypes(MFVideoFormat_I420, 64, 48);
        ExpectPicture(EncodeOne(MakeI420(64, 48).Get()), 64, 48);
    }

    // The settings of Windows' HEIF encoder, whose RGB conversion makes luma from 128 up 1 low.
    TEST_F(HevcEncoderMft, RaisesTheLumaOfWindowsHeifInput)
    {
        SetTypes(MFVideoFormat_I420, 64, 64);
        SetSetting(CODECAPI_AVEncMPVGOPSize, 1);
        SetSetting(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality);
        SetSetting(CODECAPI_AVEncVideoEncodeQP, 1);
        ComPtr<IMFMediaBuffer> buffer;
        ASSERT_HRESULT_SUCCEEDED(MFCreateMemoryBuffer(64 * 64 * 3 / 2, &buffer));
        BYTE* data = nullptr;
        buffer->Lock(&data, nullptr, nullptr);
        std::memset(data, 200, 64 * 64);
        std::memset(data + 64 * 64, 128, 64 * 64 / 2);
        buffer->Unlock();
        buffer->SetCurrentLength(64 * 64 * 3 / 2);
        const auto coded = EncodeOne(buffer.Get());

        parity::hevc::StreamDecoder decoder(0, {});
        ASSERT_TRUE(decoder.Push(coded, 0));
        decoder.Drain();
        const auto frame = decoder.NextFrame();
        ASSERT_TRUE(frame.has_value());
        EXPECT_EQ(frame->planes[0][frame->strides[0] * 32 + 32], 201);
    }

    // Smaller than the fast presets' 32 x 32 coding tree blocks.
    TEST_F(HevcEncoderMft, EncodesTinyPictures)
    {
        SetTypes(MFVideoFormat_I420, 16, 16);
        ExpectPicture(EncodeOne(MakeI420(16, 16).Get()), 16, 16);
    }

    // CODECAPI_AVEncVideoEncodeQP packs the default QP in bits 0-15 and the I-picture QP in 16-31.
    TEST_F(HevcEncoderMft, TakesTheIntraQpFromThePackedValue)
    {
        ComPtr<ICodecAPI> codec;
        ASSERT_HRESULT_SUCCEEDED(encoder_.As(&codec));
        VARIANT setting;
        VariantInit(&setting);
        setting.vt = VT_UI8;
        setting.ullVal = (30ull << 16) | 10;
        ASSERT_HRESULT_SUCCEEDED(codec->SetValue(&CODECAPI_AVEncVideoEncodeQP, &setting));
        VARIANT value;
        VariantInit(&value);
        ASSERT_HRESULT_SUCCEEDED(codec->GetValue(&CODECAPI_AVEncVideoEncodeQP, &value));
        EXPECT_EQ(value.vt, VT_UI8);
        EXPECT_EQ(value.ullVal, 30u);
    }

    // Windows' HEIF encoder asks for QP 15; the encoder codes 5 coarser unless EncoderQpOffset says otherwise.
    TEST_F(HevcEncoderMft, CodesTheRequestedQpWithTheConfiguredOffset)
    {
        constexpr wchar_t kKey[] = L"Software\\Parity\\HEVC Extension";
        DWORD saved = 0;
        DWORD size = sizeof(saved);
        const bool hadValue = RegGetValueW(HKEY_CURRENT_USER, kKey, L"EncoderQpOffset", RRF_RT_REG_DWORD, nullptr,
                                           &saved, &size) == ERROR_SUCCESS;
        wil::unique_hkey existing;
        const bool hadParityKey =
            RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Parity", 0, KEY_READ, &existing) == ERROR_SUCCESS;
        existing.reset();
        const auto restore = wil::scope_exit([&] {
            if (hadValue)
            {
                RegSetKeyValueW(HKEY_CURRENT_USER, kKey, L"EncoderQpOffset", REG_DWORD, &saved, sizeof(saved));
            }
            else if (!hadParityKey)
            {
                RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Parity");
            }
            else
            {
                RegDeleteKeyValueW(HKEY_CURRENT_USER, kKey, L"EncoderQpOffset");
            }
        });

        // Noise, so that the QP shows in the size.
        auto encodeAtQp15 = [&]() {
            SetTypes(MFVideoFormat_I420, 64, 64);
            SetSetting(CODECAPI_AVEncVideoEncodeQP, 15);
            ComPtr<IMFMediaBuffer> buffer;
            EXPECT_HRESULT_SUCCEEDED(MFCreateMemoryBuffer(64 * 64 * 3 / 2, &buffer));
            BYTE* data = nullptr;
            buffer->Lock(&data, nullptr, nullptr);
            uint32_t seed = 1;
            for (int i = 0; i < 64 * 64 * 3 / 2; ++i)
            {
                seed = seed * 1664525 + 1013904223;
                data[i] = static_cast<BYTE>(64 + (seed >> 24) / 2);
            }
            buffer->Unlock();
            buffer->SetCurrentLength(64 * 64 * 3 / 2);
            return EncodeOne(buffer.Get()).size();
        };
        DWORD zero = 0;
        ASSERT_EQ(RegSetKeyValueW(HKEY_CURRENT_USER, kKey, L"EncoderQpOffset", REG_DWORD, &zero, sizeof(zero)),
                  ERROR_SUCCESS);
        const size_t requested = encodeAtQp15();
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kKey, L"EncoderQpOffset");
        const size_t coarser = encodeAtQp15();
        EXPECT_LT(coarser, requested * 9 / 10) << "the default offset makes the picture smaller";
    }
    // A video client: a bit rate and a GOP size give predicted pictures between key pictures.
    TEST_F(HevcEncoderMft, EncodesVideoWithTheGopSize)
    {
        SetTypes(MFVideoFormat_I420, 64, 48);
        SetSetting(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_UnconstrainedVBR);
        SetSetting(CODECAPI_AVEncCommonMeanBitRate, 500'000);
        SetSetting(CODECAPI_AVEncMPVGOPSize, 3);
        std::vector<ComPtr<IMFMediaBuffer>> buffers;
        for (int i = 0; i < 4; ++i)
        {
            buffers.push_back(MakeI420(64, 48));
        }
        const auto coded = Encode(buffers);
        ASSERT_EQ(coded.size(), 4u);
        EXPECT_TRUE(coded[0].keyFrame);
        EXPECT_FALSE(coded[1].keyFrame);
        EXPECT_FALSE(coded[2].keyFrame);
        EXPECT_TRUE(coded[3].keyFrame);

        parity::hevc::StreamDecoder decoder(0, {});
        for (const auto& picture : coded)
        {
            ASSERT_TRUE(decoder.Push(picture.bytes, 0));
        }
        decoder.Drain();
        int frames = 0;
        while (decoder.NextFrame())
        {
            ++frames;
        }
        EXPECT_EQ(frames, 4);
    }

    TEST_F(HevcEncoderMft, RefusesOddSizesAndShortBuffers)
    {
        ComPtr<IMFMediaType> input;
        ASSERT_HRESULT_SUCCEEDED(MFCreateMediaType(&input));
        input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        MFSetAttributeSize(input.Get(), MF_MT_FRAME_SIZE, 97, 64);
        EXPECT_EQ(encoder_->SetInputType(0, input.Get(), 0), MF_E_INVALIDMEDIATYPE);
        MFSetAttributeSize(input.Get(), MF_MT_FRAME_SIZE, 64, 14);
        EXPECT_EQ(encoder_->SetInputType(0, input.Get(), 0), MF_E_INVALIDMEDIATYPE);

        SetTypes(MFVideoFormat_NV12, 64, 48);
        ComPtr<IMFMediaBuffer> buffer;
        ASSERT_HRESULT_SUCCEEDED(MFCreateMemoryBuffer(100, &buffer));
        buffer->SetCurrentLength(100);
        ComPtr<IMFSample> sample;
        ASSERT_HRESULT_SUCCEEDED(MFCreateSample(&sample));
        sample->AddBuffer(buffer.Get());
        EXPECT_FALSE(SUCCEEDED(encoder_->ProcessInput(0, sample.Get(), 0)));
    }
}
