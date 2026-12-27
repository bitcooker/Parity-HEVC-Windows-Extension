// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#pragma once

#include <windows.h>

#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "Common/HevcStreamDecoder.h"
#include "GpuOutput.h"
#include "Guids.h"

namespace parity::mft
{
    // A synchronous Media Foundation decoder for HEVC (MFVideoFormat_HEVC, HEVC_ES and HVCF): Annex B
    // or length-prefixed input, NV12 or P010 output, decoded by FFmpeg on the GPU or in software. With the
    // pipeline's Direct3D 11 device (MF_SA_D3D11_AWARE), output stays on the GPU; else it is in system
    // memory. Serves video players and Microsoft's HEIF decoder, which Paint uses.
    class __declspec(uuid("8E3A6C19-4D27-4B5E-9F08-2C71D4A6B953")) HevcDecoder final
        : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                              IMFTransform>
    {
    public:
        HevcDecoder() noexcept;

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

    private:
        // The output picture size: the frame size rounded up to even numbers, as NV12 and P010 need.
        [[nodiscard]] uint32_t PaddedWidth() const noexcept
        {
            return (width_ + 1) & ~1u;
        }

        [[nodiscard]] uint32_t PaddedHeight() const noexcept
        {
            return (height_ + 1) & ~1u;
        }

        [[nodiscard]] DWORD SampleSize(const GUID& subtype) const noexcept;
        Microsoft::WRL::ComPtr<IMFMediaType> MakeOutputType(const GUID& subtype) const;
        void StartDecoder();
        // Starts over on the pipeline's new Direct3D device if it replaced the old one; pictures resume
        // at the next keyframe.
        HRESULT FollowDevice();
        HRESULT WriteSample(const hevc::DecodedFrame& frame, MFT_OUTPUT_DATA_BUFFER& output);
        // WriteSample with the pipeline's device, into samples of its allocator.
        HRESULT WriteTexture(hevc::DecodedFrame& frame, MFT_OUTPUT_DATA_BUFFER& output);
        // Writes 'frame' from system memory into 'buffer', and the sample's times and flags.
        HRESULT FillBuffer(const hevc::DecodedFrame& frame, IMFMediaBuffer* buffer, bool p010);
        HRESULT StampSample(const hevc::DecodedFrame& frame, IMFSample* sample);

        std::mutex mutex_;
        Microsoft::WRL::ComPtr<IMFAttributes> attributes_;
        Microsoft::WRL::ComPtr<IMFAttributes> outputAttributes_; // the pipeline's wishes for textures
        std::unique_ptr<GpuOutput> gpu_;                         // outlives decoder_ and pending_
        Microsoft::WRL::ComPtr<IMFMediaType> inputType_;
        Microsoft::WRL::ComPtr<IMFMediaType> outputType_;
        std::unique_ptr<hevc::StreamDecoder> decoder_;
        std::vector<uint8_t> sequenceHeader_;
        uint32_t width_ = 0;  // picture size, known from the input type, the SPS or the first picture
        uint32_t height_ = 0;
        int bitDepth_ = 8;
        bool fullRange_ = false;
        std::optional<hevc::DecodedFrame> pending_; // held back across a format change
        LONGLONG duration_ = 0;
        LONGLONG nextTime_ = 0;  // for pictures without a time of their own
        bool unaligned_ = false; // HEVC_ES input: pieces cut anywhere, not one picture each
        bool discontinuity_ = true;
    };
}
