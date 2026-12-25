// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <windows.h>

#include <icodecapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>

#include "Guids.h"

struct x265_encoder;
struct x265_param;

namespace parity::mft
{
    // A synchronous Media Foundation HEVC encoder (x265): 8-bit NV12, I420/IYUV or YV12 in system memory,
    // Annex B output with parameter sets before every key picture, no B pictures, no delay. Written for
    // Windows' HEIF encoder, which Photos, Paint and Photo Viewer save HEIC with: intra-coded stills at a
    // quality from ICodecAPI (CODECAPI_AVEncCommonQuality) or a constant QP. Video clients that set a bit
    // rate get bit-rate control and GOPs.
    class __declspec(uuid("7779CDE9-0ADE-409E-84D4-3FBE599EFE46")) HevcEncoder final
        : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                              IMFTransform, ICodecAPI>
    {
    public:
        HevcEncoder() noexcept;
        ~HevcEncoder() override;

        // IMFTransform
        IFACEMETHODIMP GetStreamLimits(DWORD* inputMinimum, DWORD* inputMaximum, DWORD* outputMinimum,
                                       DWORD* outputMaximum) override;
        IFACEMETHODIMP GetStreamCount(DWORD* inputStreams, DWORD* outputStreams) override;
        IFACEMETHODIMP GetStreamIDs(DWORD inputSize, DWORD* inputIds, DWORD outputSize, DWORD* outputIds) override;
        IFACEMETHODIMP GetInputStreamInfo(DWORD stream, MFT_INPUT_STREAM_INFO* info) override;
        IFACEMETHODIMP GetOutputStreamInfo(DWORD stream, MFT_OUTPUT_STREAM_INFO* info) override;
        IFACEMETHODIMP GetAttributes(IMFAttributes** attributes) override;
        IFACEMETHODIMP GetInputStreamAttributes(DWORD stream, IMFAttributes** attributes) override;
        IFACEMETHODIMP GetOutputStreamAttributes(DWORD stream, IMFAttributes** attributes) override;
        IFACEMETHODIMP DeleteInputStream(DWORD stream) override;
        IFACEMETHODIMP AddInputStreams(DWORD count, DWORD* ids) override;
        IFACEMETHODIMP GetInputAvailableType(DWORD stream, DWORD index, IMFMediaType** type) override;
        IFACEMETHODIMP GetOutputAvailableType(DWORD stream, DWORD index, IMFMediaType** type) override;
        IFACEMETHODIMP SetInputType(DWORD stream, IMFMediaType* type, DWORD flags) override;
        IFACEMETHODIMP SetOutputType(DWORD stream, IMFMediaType* type, DWORD flags) override;
        IFACEMETHODIMP GetInputCurrentType(DWORD stream, IMFMediaType** type) override;
        IFACEMETHODIMP GetOutputCurrentType(DWORD stream, IMFMediaType** type) override;
        IFACEMETHODIMP GetInputStatus(DWORD stream, DWORD* flags) override;
        IFACEMETHODIMP GetOutputStatus(DWORD* flags) override;
        IFACEMETHODIMP SetOutputBounds(LONGLONG lower, LONGLONG upper) override;
        IFACEMETHODIMP ProcessEvent(DWORD stream, IMFMediaEvent* event) override;
        IFACEMETHODIMP ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR parameter) override;
        IFACEMETHODIMP ProcessInput(DWORD stream, IMFSample* sample, DWORD flags) override;
        IFACEMETHODIMP ProcessOutput(DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER* buffers, DWORD* status) override;

        // ICodecAPI
        IFACEMETHODIMP IsSupported(const GUID* api) override;
        IFACEMETHODIMP IsModifiable(const GUID* api) override;
        IFACEMETHODIMP GetParameterRange(const GUID* api, VARIANT* minimum, VARIANT* maximum,
                                         VARIANT* step) override;
        IFACEMETHODIMP GetParameterValues(const GUID* api, VARIANT** values, ULONG* count) override;
        IFACEMETHODIMP GetDefaultValue(const GUID* api, VARIANT* value) override;
        IFACEMETHODIMP GetValue(const GUID* api, VARIANT* value) override;
        IFACEMETHODIMP SetValue(const GUID* api, VARIANT* value) override;
        IFACEMETHODIMP RegisterForEvent(const GUID* api, LONG_PTR userData) override;
        IFACEMETHODIMP UnregisterForEvent(const GUID* api) override;
        IFACEMETHODIMP SetAllDefaults() override;
        IFACEMETHODIMP SetValueWithNotify(const GUID* api, VARIANT* value, GUID** changed, ULONG* count) override;
        IFACEMETHODIMP SetAllDefaultsWithNotify(GUID** changed, ULONG* count) override;
        IFACEMETHODIMP GetAllSettings(IStream* stream) override;
        IFACEMETHODIMP SetAllSettings(IStream* stream) override;
        IFACEMETHODIMP SetAllSettingsWithNotify(IStream* stream, GUID** changed, ULONG* count) override;

    private:
        Microsoft::WRL::ComPtr<IMFMediaType> MakeOutputType() const;
        Microsoft::WRL::ComPtr<IMFMediaType> MakeInputType(const GUID& subtype) const;
        void OpenEncoder();
        void CloseEncoder() noexcept;
        void Encode(IMFSample* sample);
        void Collect(void* nals, uint32_t count, int64_t pts, bool keyFrame);
        [[nodiscard]] uint32_t RateControlMode() const noexcept;
        [[nodiscard]] bool IsWindowsHeifInput() const noexcept;

        std::mutex mutex_;
        Microsoft::WRL::ComPtr<IMFAttributes> attributes_;
        Microsoft::WRL::ComPtr<IMFMediaType> inputType_;
        Microsoft::WRL::ComPtr<IMFMediaType> outputType_;
        GUID inputSubtype_{};
        uint32_t width_ = 0;
        uint32_t height_ = 0;
        uint32_t frameRateNumerator_ = 30;
        uint32_t frameRateDenominator_ = 1;
        bool fullRange_ = false;
        uint32_t matrix_ = 0; // MFVideoTransferMatrix, 0 when unknown

        // ICodecAPI settings.
        uint32_t quality_ = 90;      // CODECAPI_AVEncCommonQuality, 0 to 100
        uint32_t qp_ = 0;            // CODECAPI_AVEncVideoEncodeQP, 0 when not set
        uint32_t speed_ = 50;        // CODECAPI_AVEncCommonQualityVsSpeed, 0 (fast) to 100 (good)
        uint32_t meanBitRate_ = 0;   // CODECAPI_AVEncCommonMeanBitRate or MF_MT_AVG_BITRATE, bits per second
        int rateControl_ = -1;       // CODECAPI_AVEncCommonRateControlMode, -1 when not set
        uint32_t gop_ = 0;           // CODECAPI_AVEncMPVGOPSize, 0 when not set
        bool forceKeyFrame_ = false; // CODECAPI_AVEncVideoForceKeyFrame for the next picture

        x265_param* param_ = nullptr;
        x265_encoder* encoder_ = nullptr;
        std::map<int64_t, std::pair<LONGLONG, LONGLONG>> times_; // pts -> sample time and duration
        int64_t nextPts_ = 0;
        std::deque<Microsoft::WRL::ComPtr<IMFSample>> output_;
        bool draining_ = false;
    };
}
