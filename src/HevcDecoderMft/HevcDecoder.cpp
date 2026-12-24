// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HevcDecoder.h"

#include <mfapi.h>
#include <mferror.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <span>
#include <thread>

#include <wil/result.h>

#include "Common/HevcBitstream.h"
#include "Common/Tracing.h"

using Microsoft::WRL::ComPtr;

namespace parity::mft
{
    namespace
    {
        // Larger sequence headers are not believed.
        constexpr UINT32 kMaxSequenceHeader = 1u << 20;

        bool IsSupportedInput(const GUID& subtype)
        {
            return subtype == MFVideoFormat_HEVC || subtype == MFVideoFormat_HEVC_ES || subtype == MFVideoFormat_HVCF;
        }

        bool IsSupportedOutput(const GUID& subtype)
        {
            return subtype == MFVideoFormat_NV12 || subtype == MFVideoFormat_P010;
        }

        // Worker threads help large video pictures (tiles and wavefronts); for small ones, such as the
        // 512 x 512 tiles Microsoft's HEIF decoder sends one per decoder, starting them costs more.
        int DecoderThreads(uint32_t width, uint32_t height)
        {
            if (uint64_t{width} * height <= 1024u * 1024u)
            {
                return 0;
            }
            return static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 4u));
        }

        // Turns any exception into an HRESULT at the COM boundary.
        HRESULT CaughtResult() noexcept
        {
            try
            {
                throw;
            }
            catch (const std::bad_alloc&)
            {
                return E_OUTOFMEMORY;
            }
            catch (const wil::ResultException& error)
            {
                return error.GetErrorCode();
            }
            catch (...)
            {
                return E_UNEXPECTED;
            }
        }

        // Reads sample 'x' of 'row' with the frame's sample size.
        inline uint32_t Sample(const uint8_t* row, uint32_t x, bool wide)
        {
            if (wide)
            {
                uint16_t value = 0;
                std::memcpy(&value, row + size_t{x} * 2, 2);
                return value;
            }
            return row[x];
        }

        // Writes NV12 (8 bits) or P010 (16-bit containers, MSB-aligned) from a decoded frame of any chroma
        // format and bit depth. The padded edge repeats the last row and column.
        void Convert(const hevc::DecodedFrame& frame, bool p010, uint32_t width, uint32_t height, uint8_t* luma,
                     LONG pitch, uint8_t* chroma)
        {
            const bool wide = frame.bitDepth > 8;
            const int depth = frame.bitDepth;
            auto scale = [&](uint32_t value) -> uint32_t {
                if (p010)
                {
                    return depth >= 16 ? value : value << (16 - depth);
                }
                return depth > 8 ? value >> (depth - 8) : value << (8 - depth);
            };
            auto put = [&](uint8_t* row, uint32_t x, uint32_t value) {
                if (p010)
                {
                    const auto sample = static_cast<uint16_t>(value);
                    std::memcpy(row + size_t{x} * 2, &sample, 2);
                }
                else
                {
                    row[x] = static_cast<uint8_t>(value);
                }
            };
            for (uint32_t y = 0; y < height; ++y)
            {
                const uint8_t* source = frame.planes[0].data() + frame.strides[0] * std::min(y, frame.height - 1);
                uint8_t* target = luma + static_cast<ptrdiff_t>(pitch) * y;
                for (uint32_t x = 0; x < width; ++x)
                {
                    put(target, x, scale(Sample(source, std::min(x, frame.width - 1), wide)));
                }
            }
            const uint32_t neutral = scale(1u << (depth - 1));
            for (uint32_t y = 0; y < height / 2; ++y)
            {
                uint8_t* target = chroma + static_cast<ptrdiff_t>(pitch) * y;
                if (frame.chroma == 0)
                {
                    for (uint32_t x = 0; x < width / 2; ++x)
                    {
                        put(target, 2 * x, neutral);
                        put(target, 2 * x + 1, neutral);
                    }
                    continue;
                }
                // The chroma sample that covers output position (x, y) of the 4:2:0 grid.
                const uint32_t sourceY = std::min(frame.chroma == 1 ? y : 2 * y, frame.chromaHeight - 1);
                const uint8_t* cb = frame.planes[1].data() + frame.strides[1] * sourceY;
                const uint8_t* cr = frame.planes[2].data() + frame.strides[2] * sourceY;
                for (uint32_t x = 0; x < width / 2; ++x)
                {
                    const uint32_t sourceX = std::min(frame.chroma == 3 ? 2 * x : x, frame.chromaWidth - 1);
                    put(target, 2 * x, scale(Sample(cb, sourceX, wide)));
                    put(target, 2 * x + 1, scale(Sample(cr, sourceX, wide)));
                }
            }
        }
    }

    HevcDecoder::HevcDecoder() noexcept
    {
        if (SUCCEEDED(MFCreateAttributes(&attributes_, 3)))
        {
            (void)attributes_->SetUINT32(MF_SA_D3D_AWARE, FALSE);
            (void)attributes_->SetUINT32(MF_SA_D3D11_AWARE, FALSE);
            (void)attributes_->SetUINT32(MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE, TRUE);
        }
    }

    IFACEMETHODIMP HevcDecoder::GetStreamLimits(DWORD* inputMinimum, DWORD* inputMaximum, DWORD* outputMinimum,
                                                DWORD* outputMaximum)
    {
        RETURN_HR_IF_NULL(E_POINTER, inputMinimum);
        RETURN_HR_IF_NULL(E_POINTER, inputMaximum);
        RETURN_HR_IF_NULL(E_POINTER, outputMinimum);
        RETURN_HR_IF_NULL(E_POINTER, outputMaximum);
        *inputMinimum = *inputMaximum = *outputMinimum = *outputMaximum = 1;
        return S_OK;
    }

    IFACEMETHODIMP HevcDecoder::GetStreamCount(DWORD* inputStreams, DWORD* outputStreams)
    {
        RETURN_HR_IF_NULL(E_POINTER, inputStreams);
        RETURN_HR_IF_NULL(E_POINTER, outputStreams);
        *inputStreams = *outputStreams = 1;
        return S_OK;
    }

    IFACEMETHODIMP HevcDecoder::GetStreamIDs(DWORD, DWORD*, DWORD, DWORD*)
    {
        return E_NOTIMPL; // stream ids are 0
    }

    IFACEMETHODIMP HevcDecoder::GetInputStreamInfo(DWORD stream, MFT_INPUT_STREAM_INFO* info)
    {
        RETURN_HR_IF_NULL(E_POINTER, info);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        *info = {};
        info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
        return S_OK;
    }

    IFACEMETHODIMP HevcDecoder::GetOutputStreamInfo(DWORD stream, MFT_OUTPUT_STREAM_INFO* info)
    {
        RETURN_HR_IF_NULL(E_POINTER, info);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        const std::lock_guard lock(mutex_);
        *info = {};
        info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                        MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE;
        GUID subtype = MFVideoFormat_NV12;
        if (outputType_)
        {
            (void)outputType_->GetGUID(MF_MT_SUBTYPE, &subtype);
        }
        info->cbSize = SampleSize(subtype);
        return S_OK;
    }

    IFACEMETHODIMP HevcDecoder::GetAttributes(IMFAttributes** attributes)
    {
        RETURN_HR_IF_NULL(E_POINTER, attributes);
        RETURN_HR_IF_NULL(E_OUTOFMEMORY, attributes_);
        return attributes_.CopyTo(attributes);
    }

    IFACEMETHODIMP HevcDecoder::GetInputStreamAttributes(DWORD, IMFAttributes**)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcDecoder::GetOutputStreamAttributes(DWORD, IMFAttributes**)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcDecoder::DeleteInputStream(DWORD)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcDecoder::AddInputStreams(DWORD, DWORD*)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcDecoder::GetInputAvailableType(DWORD stream, DWORD index, IMFMediaType** type)
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, type);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        static const GUID kSubtypes[] = {MFVideoFormat_HEVC, MFVideoFormat_HEVC_ES};
        RETURN_HR_IF(MF_E_NO_MORE_TYPES, index >= ARRAYSIZE(kSubtypes));
        ComPtr<IMFMediaType> result;
        RETURN_IF_FAILED(MFCreateMediaType(&result));
        RETURN_IF_FAILED(result->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        RETURN_IF_FAILED(result->SetGUID(MF_MT_SUBTYPE, kSubtypes[index]));
        *type = result.Detach();
        return S_OK;
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcDecoder::GetOutputAvailableType(DWORD stream, DWORD index, IMFMediaType** type)
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, type);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        const std::lock_guard lock(mutex_);
        RETURN_HR_IF(MF_E_TRANSFORM_TYPE_NOT_SET, !inputType_);
        RETURN_HR_IF(MF_E_NO_MORE_TYPES, index > 1);
        // The format that keeps all bits comes first.
        const bool wide = bitDepth_ > 8;
        const GUID& subtype = (index == 0) == wide ? MFVideoFormat_P010 : MFVideoFormat_NV12;
        *type = MakeOutputType(subtype).Detach();
        return S_OK;
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcDecoder::SetInputType(DWORD stream, IMFMediaType* type, DWORD flags)
    try
    {
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        RETURN_HR_IF(E_INVALIDARG, (flags & ~MFT_SET_TYPE_TEST_ONLY) != 0);
        const std::lock_guard lock(mutex_);
        if (type == nullptr)
        {
            RETURN_HR_IF(S_OK, (flags & MFT_SET_TYPE_TEST_ONLY) != 0);
            inputType_.Reset();
            outputType_.Reset();
            decoder_.reset();
            return S_OK;
        }
        GUID major{};
        GUID subtype{};
        RETURN_IF_FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major));
        RETURN_IF_FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
        RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, major != MFMediaType_Video || !IsSupportedInput(subtype));

        std::vector<uint8_t> header;
        UINT32 headerSize = 0;
        if (SUCCEEDED(type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &headerSize)) && headerSize > 0)
        {
            RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, headerSize > kMaxSequenceHeader);
            header.resize(headerSize);
            RETURN_IF_FAILED(type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header.data(), headerSize, nullptr));
        }
        // The size: from the SPS when the type carries one, else from the type.
        UINT32 width = 0;
        UINT32 height = 0;
        (void)MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height);
        const auto sequence = hevc::ParseSequenceInfo(header);
        if (sequence)
        {
            width = sequence->width;
            height = sequence->height;
        }
        RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, uint64_t{width} * height > 16384ull * 16384ull);
        if ((flags & MFT_SET_TYPE_TEST_ONLY) != 0)
        {
            return S_OK;
        }

        inputType_ = type;
        sequenceHeader_ = std::move(header);
        width_ = width;
        height_ = height;
        bitDepth_ = sequence ? sequence->bitDepth : 8;
        fullRange_ = sequence ? sequence->colour.fullRange : false;
        outputType_.Reset();
        pending_.reset();
        StartDecoder();
        return S_OK;
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcDecoder::SetOutputType(DWORD stream, IMFMediaType* type, DWORD flags)
    try
    {
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        RETURN_HR_IF(E_INVALIDARG, (flags & ~MFT_SET_TYPE_TEST_ONLY) != 0);
        const std::lock_guard lock(mutex_);
        if (type == nullptr)
        {
            if ((flags & MFT_SET_TYPE_TEST_ONLY) == 0)
            {
                outputType_.Reset();
            }
            return S_OK;
        }
        RETURN_HR_IF(MF_E_TRANSFORM_TYPE_NOT_SET, !inputType_);
        GUID major{};
        GUID subtype{};
        RETURN_IF_FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major));
        RETURN_IF_FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
        RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, major != MFMediaType_Video || !IsSupportedOutput(subtype));
        UINT32 width = 0;
        UINT32 height = 0;
        if (SUCCEEDED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height)) && width_ != 0)
        {
            RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, width != PaddedWidth() || height != PaddedHeight());
        }
        if ((flags & MFT_SET_TYPE_TEST_ONLY) == 0)
        {
            outputType_ = MakeOutputType(subtype);
        }
        return S_OK;
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcDecoder::GetInputCurrentType(DWORD stream, IMFMediaType** type)
    {
        RETURN_HR_IF_NULL(E_POINTER, type);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        const std::lock_guard lock(mutex_);
        RETURN_HR_IF(MF_E_TRANSFORM_TYPE_NOT_SET, !inputType_);
        return inputType_.CopyTo(type);
    }

    IFACEMETHODIMP HevcDecoder::GetOutputCurrentType(DWORD stream, IMFMediaType** type)
    {
        RETURN_HR_IF_NULL(E_POINTER, type);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        const std::lock_guard lock(mutex_);
        RETURN_HR_IF(MF_E_TRANSFORM_TYPE_NOT_SET, !outputType_);
        return outputType_.CopyTo(type);
    }

    IFACEMETHODIMP HevcDecoder::GetInputStatus(DWORD stream, DWORD* flags)
    {
        RETURN_HR_IF_NULL(E_POINTER, flags);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        const std::lock_guard lock(mutex_);
        const bool full = pending_ || (decoder_ && decoder_->Busy());
        *flags = full ? 0 : MFT_INPUT_STATUS_ACCEPT_DATA;
        return S_OK;
    }

    IFACEMETHODIMP HevcDecoder::GetOutputStatus(DWORD* flags)
    {
        RETURN_HR_IF_NULL(E_POINTER, flags);
        const std::lock_guard lock(mutex_);
        *flags = (pending_ || (decoder_ && decoder_->HasFrames())) ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
        return S_OK;
    }

    IFACEMETHODIMP HevcDecoder::SetOutputBounds(LONGLONG, LONGLONG)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcDecoder::ProcessEvent(DWORD, IMFMediaEvent*)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcDecoder::ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR parameter)
    try
    {
        const std::lock_guard lock(mutex_);
        switch (message)
        {
        case MFT_MESSAGE_COMMAND_FLUSH:
            pending_.reset();
            if (decoder_)
            {
                StartDecoder();
            }
            return S_OK;
        case MFT_MESSAGE_COMMAND_DRAIN:
            if (decoder_)
            {
                decoder_->Drain();
            }
            return S_OK;
        case MFT_MESSAGE_SET_D3D_MANAGER:
            // System memory only; the pipeline then converts or uploads as needed.
            return parameter == 0 ? S_OK : E_NOTIMPL;
        case MFT_MESSAGE_NOTIFY_BEGIN_STREAMING:
        case MFT_MESSAGE_NOTIFY_END_STREAMING:
        case MFT_MESSAGE_NOTIFY_START_OF_STREAM:
        case MFT_MESSAGE_NOTIFY_END_OF_STREAM:
        case MFT_MESSAGE_COMMAND_MARKER:
        default:
            return S_OK;
        }
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcDecoder::ProcessInput(DWORD stream, IMFSample* sample, DWORD flags)
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, sample);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        RETURN_HR_IF(E_INVALIDARG, flags != 0);
        const std::lock_guard lock(mutex_);
        RETURN_HR_IF(MF_E_TRANSFORM_TYPE_NOT_SET, !inputType_ || !outputType_ || !decoder_);
        RETURN_HR_IF(MF_E_NOTACCEPTING, pending_ || decoder_->Busy());

        LONGLONG time = 0;
        (void)sample->GetSampleTime(&time);
        LONGLONG duration = 0;
        if (SUCCEEDED(sample->GetSampleDuration(&duration)) && duration > 0)
        {
            duration_ = duration;
        }
        ComPtr<IMFMediaBuffer> buffer;
        RETURN_IF_FAILED(sample->ConvertToContiguousBuffer(&buffer));
        BYTE* data = nullptr;
        DWORD length = 0;
        RETURN_IF_FAILED(buffer->Lock(&data, nullptr, &length));
        const auto unlock = wil::scope_exit([&] { (void)buffer->Unlock(); });
        // Damaged samples are dropped rather than ending the stream.
        (void)decoder_->Push(std::span<const uint8_t>(data, length), time);
        return S_OK;
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcDecoder::ProcessOutput(DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER* buffers, DWORD* status)
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, buffers);
        RETURN_HR_IF_NULL(E_POINTER, status);
        RETURN_HR_IF(E_INVALIDARG, count != 1 || flags != 0);
        *status = 0;
        buffers[0].dwStatus = 0;
        buffers[0].pEvents = nullptr;
        const std::lock_guard lock(mutex_);
        RETURN_HR_IF(MF_E_TRANSFORM_TYPE_NOT_SET, !inputType_ || !decoder_);

        std::optional<hevc::DecodedFrame> frame = std::move(pending_);
        pending_.reset();
        if (!frame)
        {
            frame = decoder_->NextFrame();
        }
        if (!frame)
        {
            return MF_E_TRANSFORM_NEED_MORE_INPUT;
        }

        // A picture of another size or bit depth than announced: the caller must pick the output type
        // again (MF_E_TRANSFORM_STREAM_CHANGE), then asks for the held-back picture once more.
        const bool sizeChanged = ((frame->width + 1) & ~1u) != PaddedWidth() ||
                                 ((frame->height + 1) & ~1u) != PaddedHeight();
        if (sizeChanged || !outputType_)
        {
            const bool wasKnown = width_ != 0;
            width_ = frame->width;
            height_ = frame->height;
            bitDepth_ = frame->bitDepth;
            fullRange_ = frame->fullRange;
            pending_ = std::move(frame);
            if (outputType_ || wasKnown)
            {
                outputType_.Reset();
                buffers[0].dwStatus = MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE;
                TraceLoggingWrite(g_parityProvider, "VideoFormatChanged", TraceLoggingUInt32(width_, "Width"),
                                  TraceLoggingUInt32(height_, "Height"), TraceLoggingInt32(bitDepth_, "BitDepth"));
                return MF_E_TRANSFORM_STREAM_CHANGE;
            }
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        }
        return WriteSample(*frame, buffers[0]);
    }
    catch (...)
    {
        return CaughtResult();
    }

    DWORD HevcDecoder::SampleSize(const GUID& subtype) const noexcept
    {
        const uint64_t bytes = uint64_t{PaddedWidth()} * PaddedHeight() * 3 / 2 * (subtype == MFVideoFormat_P010 ? 2 : 1);
        return bytes > MAXDWORD ? MAXDWORD : static_cast<DWORD>(bytes);
    }

    ComPtr<IMFMediaType> HevcDecoder::MakeOutputType(const GUID& subtype) const
    {
        ComPtr<IMFMediaType> type;
        THROW_IF_FAILED(MFCreateMediaType(&type));
        THROW_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        THROW_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, subtype));
        THROW_IF_FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
        THROW_IF_FAILED(type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
        THROW_IF_FAILED(type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE));
        THROW_IF_FAILED(
            type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, fullRange_ ? MFNominalRange_0_255 : MFNominalRange_16_235));
        if (width_ != 0 && height_ != 0)
        {
            const uint32_t width = PaddedWidth();
            const uint32_t height = PaddedHeight();
            THROW_IF_FAILED(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, width, height));
            THROW_IF_FAILED(type->SetUINT32(MF_MT_DEFAULT_STRIDE, width * (subtype == MFVideoFormat_P010 ? 2 : 1)));
            THROW_IF_FAILED(type->SetUINT32(MF_MT_SAMPLE_SIZE, SampleSize(subtype)));
            if (width != width_ || height != height_)
            {
                MFVideoArea area{};
                area.Area = {static_cast<LONG>(width_), static_cast<LONG>(height_)};
                THROW_IF_FAILED(type->SetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<const UINT8*>(&area),
                                              sizeof(area)));
            }
        }
        // What the container said about timing, shape and colour carries over.
        UINT32 numerator = 1;
        UINT32 denominator = 1;
        if (inputType_ && SUCCEEDED(MFGetAttributeRatio(inputType_.Get(), MF_MT_PIXEL_ASPECT_RATIO, &numerator,
                                                        &denominator)))
        {
            THROW_IF_FAILED(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, numerator, denominator));
        }
        else
        {
            THROW_IF_FAILED(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
        }
        if (inputType_)
        {
            for (const GUID& key : {MF_MT_FRAME_RATE, MF_MT_VIDEO_PRIMARIES, MF_MT_TRANSFER_FUNCTION, MF_MT_YUV_MATRIX,
                                    MF_MT_VIDEO_CHROMA_SITING})
            {
                PROPVARIANT item;
                PropVariantInit(&item);
                if (SUCCEEDED(inputType_->GetItem(key, &item)))
                {
                    (void)type->SetItem(key, item);
                }
                (void)PropVariantClear(&item);
            }
        }
        return type;
    }

    void HevcDecoder::StartDecoder()
    {
        decoder_ = std::make_unique<hevc::StreamDecoder>(DecoderThreads(width_, height_), sequenceHeader_);
        discontinuity_ = true;
    }

    HRESULT HevcDecoder::WriteSample(const hevc::DecodedFrame& frame, MFT_OUTPUT_DATA_BUFFER& output)
    {
        GUID subtype = MFVideoFormat_NV12;
        RETURN_IF_FAILED(outputType_->GetGUID(MF_MT_SUBTYPE, &subtype));
        const bool p010 = subtype == MFVideoFormat_P010;
        const DWORD size = SampleSize(subtype);
        const uint32_t width = PaddedWidth();
        const uint32_t height = PaddedHeight();

        ComPtr<IMFSample> sample = output.pSample;
        ComPtr<IMFMediaBuffer> buffer;
        if (!sample)
        {
            RETURN_IF_FAILED(MFCreateSample(&sample));
            RETURN_IF_FAILED(MFCreateMemoryBuffer(size, &buffer));
            RETURN_IF_FAILED(sample->AddBuffer(buffer.Get()));
        }
        else
        {
            RETURN_IF_FAILED(sample->GetBufferByIndex(0, &buffer));
        }

        // A 2-D buffer has its own pitch; a plain buffer gets the default one.
        ComPtr<IMF2DBuffer2> buffer2d;
        if (SUCCEEDED(buffer.As(&buffer2d)))
        {
            BYTE* scanline = nullptr;
            LONG pitch = 0;
            BYTE* start = nullptr;
            DWORD length = 0;
            RETURN_IF_FAILED(buffer2d->Lock2DSize(MF2DBuffer_LockFlags_Write, &scanline, &pitch, &start, &length));
            const auto unlock = wil::scope_exit([&] { (void)buffer2d->Unlock2D(); });
            const LONG rowBytes = static_cast<LONG>(width * (p010 ? 2 : 1));
            RETURN_HR_IF(MF_E_BUFFERTOOSMALL, pitch < rowBytes || scanline < start ||
                                                  uint64_t(scanline - start) > length ||
                                                  uint64_t(pitch) * height * 3 / 2 >
                                                      uint64_t(length) - uint64_t(scanline - start));
            Convert(frame, p010, width, height, scanline, pitch, scanline + static_cast<ptrdiff_t>(pitch) * height);
        }
        else
        {
            BYTE* data = nullptr;
            DWORD capacity = 0;
            RETURN_IF_FAILED(buffer->Lock(&data, &capacity, nullptr));
            const auto unlock = wil::scope_exit([&] { (void)buffer->Unlock(); });
            RETURN_HR_IF(MF_E_BUFFERTOOSMALL, capacity < size);
            const LONG pitch = static_cast<LONG>(width * (p010 ? 2 : 1));
            Convert(frame, p010, width, height, data, pitch, data + static_cast<ptrdiff_t>(pitch) * height);
        }
        RETURN_IF_FAILED(buffer->SetCurrentLength(size));

        RETURN_IF_FAILED(sample->SetSampleTime(frame.timestamp));
        if (duration_ > 0)
        {
            RETURN_IF_FAILED(sample->SetSampleDuration(duration_));
        }
        RETURN_IF_FAILED(sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE));
        if (discontinuity_)
        {
            RETURN_IF_FAILED(sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE));
            discontinuity_ = false;
        }
        if (!output.pSample)
        {
            output.pSample = sample.Detach();
        }
        return S_OK;
    }
}
