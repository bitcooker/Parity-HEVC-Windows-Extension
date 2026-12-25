// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HevcEncoder.h"

#include <codecapi.h>
#include <mfapi.h>
#include <mferror.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <vector>

#include <wil/resource.h>
#include <wil/result.h>
#include <x265.h>

#include "Common/Tracing.h"

using Microsoft::WRL::ComPtr;

namespace parity::mft
{
    namespace
    {
        // Larger pictures are refused (x265's own limit is 16384 in either direction); HEVC's smallest
        // coding tree block is 16 x 16, and x265 needs at least one.
        constexpr uint32_t kMaxDimension = 16384;
        constexpr uint32_t kMinDimension = 16;

        bool IsValidSize(uint32_t width, uint32_t height)
        {
            return width >= kMinDimension && height >= kMinDimension && width <= kMaxDimension &&
                   height <= kMaxDimension && ((width | height) & 1) == 0; // 4:2:0 needs even sizes
        }


        bool IsSupportedInput(const GUID& subtype)
        {
            return subtype == MFVideoFormat_NV12 || subtype == MFVideoFormat_I420 || subtype == MFVideoFormat_IYUV ||
                   subtype == MFVideoFormat_YV12;
        }

        bool IsSupportedOutput(const GUID& subtype)
        {
            return subtype == MFVideoFormat_HEVC || subtype == MFVideoFormat_HVCF;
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

        // The ICodecAPI settings the encoder takes.
        bool IsKnownApi(const GUID& api)
        {
            return api == CODECAPI_AVEncCommonQuality || api == CODECAPI_AVEncCommonQualityVsSpeed ||
                   api == CODECAPI_AVEncCommonRateControlMode || api == CODECAPI_AVEncCommonMeanBitRate ||
                   api == CODECAPI_AVEncMPVGOPSize || api == CODECAPI_AVEncMPVDefaultBPictureCount ||
                   api == CODECAPI_AVEncVideoForceKeyFrame || api == CODECAPI_AVLowLatencyMode ||
                   api == CODECAPI_AVEncVideoEncodeQP;
        }

        // A VARIANT as an unsigned number, for the integer and boolean settings.
        bool ToUInt32(const VARIANT& value, uint32_t& result)
        {
            switch (value.vt)
            {
            case VT_UI4:
                result = value.ulVal;
                return true;
            case VT_I4:
            case VT_INT:
                result = static_cast<uint32_t>(std::max(value.lVal, 0L));
                return true;
            case VT_UI8:
                result = static_cast<uint32_t>(std::min<ULONGLONG>(value.ullVal, UINT32_MAX));
                return true;
            case VT_BOOL:
                result = value.boolVal != VARIANT_FALSE ? 1 : 0;
                return true;
            default:
                return false;
            }
        }

        // x265's constant rate factor for a quality from 0 to 100: 90, a typical default, gives
        // about 22, which keeps photos visually lossless at sizes close to a phone camera's.
        float QualityToCrf(uint32_t quality)
        {
            quality = std::min(quality, 100u);
            return 15.0f + static_cast<float>(100 - quality) * 0.7f;
        }

        // Added to a constant QP a client asks for. Windows' HEIF encoder asks for QP 15 by default, finer
        // than phone cameras encode, so re-saving a photo (rotating it in Photo Viewer, for example) made it
        // 35 to 60 % larger without visible gain; at QP 20 it stays about the original size, above 43 dB
        // PSNR. HKCU or HKLM "Software\Parity\HEVC Extension" EncoderQpOffset (DWORD, may be negative)
        // changes it; 0 encodes at the requested QP.
        constexpr int kDefaultQpOffset = 5;

        int QpOffset()
        {
            constexpr wchar_t kKey[] = L"Software\\Parity\\HEVC Extension";
            for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE})
            {
                DWORD value = 0;
                DWORD size = sizeof(value);
                if (RegGetValueW(root, kKey, L"EncoderQpOffset", RRF_RT_REG_DWORD, nullptr, &value, &size) ==
                    ERROR_SUCCESS)
                {
                    return std::clamp(static_cast<int>(value), -51, 51);
                }
            }
            return kDefaultQpOffset;
        }

        // x265's colour description codes from Media Foundation's.
        int MatrixCode(uint32_t matrix)
        {
            switch (matrix)
            {
            case MFVideoTransferMatrix_BT709:
                return 1;
            case MFVideoTransferMatrix_BT601:
                return 6;
            case MFVideoTransferMatrix_SMPTE240M:
                return 7;
            case MFVideoTransferMatrix_BT2020_10:
            case MFVideoTransferMatrix_BT2020_12:
                return 9;
            default:
                return 2; // unspecified
            }
        }
    }

    HevcEncoder::HevcEncoder() noexcept
    {
        if (SUCCEEDED(MFCreateAttributes(&attributes_, 2)))
        {
            (void)attributes_->SetUINT32(MF_SA_D3D_AWARE, FALSE);
            (void)attributes_->SetUINT32(MF_SA_D3D11_AWARE, FALSE);
        }
    }

    HevcEncoder::~HevcEncoder()
    {
        CloseEncoder();
    }

    void HevcEncoder::CloseEncoder() noexcept
    {
        if (encoder_ != nullptr)
        {
            x265_encoder_close(encoder_);
            encoder_ = nullptr;
        }
        if (param_ != nullptr)
        {
            x265_param_free(param_);
            param_ = nullptr;
        }
        times_.clear();
        output_.clear();
        draining_ = false;
    }

    IFACEMETHODIMP HevcEncoder::GetStreamLimits(DWORD* inputMinimum, DWORD* inputMaximum, DWORD* outputMinimum,
                                                DWORD* outputMaximum)
    {
        RETURN_HR_IF_NULL(E_POINTER, inputMinimum);
        RETURN_HR_IF_NULL(E_POINTER, inputMaximum);
        RETURN_HR_IF_NULL(E_POINTER, outputMinimum);
        RETURN_HR_IF_NULL(E_POINTER, outputMaximum);
        *inputMinimum = *inputMaximum = *outputMinimum = *outputMaximum = 1;
        return S_OK;
    }

    IFACEMETHODIMP HevcEncoder::GetStreamCount(DWORD* inputStreams, DWORD* outputStreams)
    {
        RETURN_HR_IF_NULL(E_POINTER, inputStreams);
        RETURN_HR_IF_NULL(E_POINTER, outputStreams);
        *inputStreams = *outputStreams = 1;
        return S_OK;
    }

    IFACEMETHODIMP HevcEncoder::GetStreamIDs(DWORD, DWORD*, DWORD, DWORD*)
    {
        return E_NOTIMPL; // stream ids are 0
    }

    IFACEMETHODIMP HevcEncoder::GetInputStreamInfo(DWORD stream, MFT_INPUT_STREAM_INFO* info)
    {
        RETURN_HR_IF_NULL(E_POINTER, info);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        const std::lock_guard lock(mutex_);
        *info = {};
        info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                        MFT_INPUT_STREAM_FIXED_SAMPLE_SIZE;
        info->cbSize = width_ * height_ * 3 / 2;
        return S_OK;
    }

    IFACEMETHODIMP HevcEncoder::GetOutputStreamInfo(DWORD stream, MFT_OUTPUT_STREAM_INFO* info)
    {
        RETURN_HR_IF_NULL(E_POINTER, info);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        *info = {};
        // The encoder allocates its output samples, sized to each picture.
        info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                        MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
        return S_OK;
    }

    IFACEMETHODIMP HevcEncoder::GetAttributes(IMFAttributes** attributes)
    {
        RETURN_HR_IF_NULL(E_POINTER, attributes);
        RETURN_HR_IF_NULL(E_OUTOFMEMORY, attributes_);
        return attributes_.CopyTo(attributes);
    }

    IFACEMETHODIMP HevcEncoder::GetInputStreamAttributes(DWORD, IMFAttributes**)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::GetOutputStreamAttributes(DWORD, IMFAttributes**)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::DeleteInputStream(DWORD)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::AddInputStreams(DWORD, DWORD*)
    {
        return E_NOTIMPL;
    }

    ComPtr<IMFMediaType> HevcEncoder::MakeOutputType() const
    {
        ComPtr<IMFMediaType> type;
        THROW_IF_FAILED(MFCreateMediaType(&type));
        THROW_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        THROW_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_HEVC));
        THROW_IF_FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
        THROW_IF_FAILED(type->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH265VProfile_Main_420_8));
        if (width_ != 0)
        {
            THROW_IF_FAILED(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, width_, height_));
            THROW_IF_FAILED(
                MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, frameRateNumerator_, frameRateDenominator_));
            THROW_IF_FAILED(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
        }
        return type;
    }

    ComPtr<IMFMediaType> HevcEncoder::MakeInputType(const GUID& subtype) const
    {
        ComPtr<IMFMediaType> type;
        THROW_IF_FAILED(MFCreateMediaType(&type));
        THROW_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        THROW_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, subtype));
        THROW_IF_FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
        if (width_ != 0)
        {
            THROW_IF_FAILED(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, width_, height_));
            THROW_IF_FAILED(
                MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, frameRateNumerator_, frameRateDenominator_));
            THROW_IF_FAILED(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
        }
        return type;
    }

    IFACEMETHODIMP HevcEncoder::GetInputAvailableType(DWORD stream, DWORD index, IMFMediaType** type)
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, type);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        static const GUID kSubtypes[] = {MFVideoFormat_NV12, MFVideoFormat_I420, MFVideoFormat_IYUV,
                                         MFVideoFormat_YV12};
        RETURN_HR_IF(MF_E_NO_MORE_TYPES, index >= ARRAYSIZE(kSubtypes));
        const std::lock_guard lock(mutex_);
        *type = MakeInputType(kSubtypes[index]).Detach();
        return S_OK;
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcEncoder::GetOutputAvailableType(DWORD stream, DWORD index, IMFMediaType** type)
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, type);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        RETURN_HR_IF(MF_E_NO_MORE_TYPES, index > 0);
        const std::lock_guard lock(mutex_);
        *type = MakeOutputType().Detach();
        return S_OK;
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcEncoder::SetInputType(DWORD stream, IMFMediaType* type, DWORD flags)
    try
    {
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        RETURN_HR_IF(E_INVALIDARG, (flags & ~MFT_SET_TYPE_TEST_ONLY) != 0);
        const std::lock_guard lock(mutex_);
        if (type == nullptr)
        {
            if ((flags & MFT_SET_TYPE_TEST_ONLY) == 0)
            {
                inputType_.Reset();
                CloseEncoder();
            }
            return S_OK;
        }
        GUID major{};
        GUID subtype{};
        RETURN_IF_FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major));
        RETURN_IF_FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
        RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, major != MFMediaType_Video || !IsSupportedInput(subtype));
        UINT32 width = 0;
        UINT32 height = 0;
        RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height)));
        RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, !IsValidSize(width, height));
        if (outputType_)
        {
            UINT32 outputWidth = 0;
            UINT32 outputHeight = 0;
            if (SUCCEEDED(MFGetAttributeSize(outputType_.Get(), MF_MT_FRAME_SIZE, &outputWidth, &outputHeight)))
            {
                RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, outputWidth != width || outputHeight != height);
            }
        }
        if ((flags & MFT_SET_TYPE_TEST_ONLY) != 0)
        {
            return S_OK;
        }
        CloseEncoder();
        inputType_ = type;
        inputSubtype_ = subtype;
        width_ = width;
        height_ = height;
        UINT32 numerator = 0;
        UINT32 denominator = 0;
        if (SUCCEEDED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &numerator, &denominator)) && numerator != 0 &&
            denominator != 0)
        {
            frameRateNumerator_ = numerator;
            frameRateDenominator_ = denominator;
        }
        fullRange_ = MFGetAttributeUINT32(type, MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235) ==
                     MFNominalRange_0_255;
        matrix_ = MFGetAttributeUINT32(type, MF_MT_YUV_MATRIX, 0);
        return S_OK;
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcEncoder::SetOutputType(DWORD stream, IMFMediaType* type, DWORD flags)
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
                CloseEncoder();
            }
            return S_OK;
        }
        GUID major{};
        GUID subtype{};
        RETURN_IF_FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major));
        RETURN_IF_FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
        RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, major != MFMediaType_Video || !IsSupportedOutput(subtype));
        UINT32 width = 0;
        UINT32 height = 0;
        if (SUCCEEDED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height)))
        {
            RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, !IsValidSize(width, height));
            RETURN_HR_IF(MF_E_INVALIDMEDIATYPE, inputType_ && (width != width_ || height != height_));
        }
        if ((flags & MFT_SET_TYPE_TEST_ONLY) != 0)
        {
            return S_OK;
        }
        CloseEncoder();
        ComPtr<IMFMediaType> copy;
        RETURN_IF_FAILED(MFCreateMediaType(&copy));
        RETURN_IF_FAILED(type->CopyAllItems(copy.Get()));
        outputType_ = copy;
        if (!inputType_ && width != 0)
        {
            width_ = width;
            height_ = height;
            UINT32 numerator = 0;
            UINT32 denominator = 0;
            if (SUCCEEDED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &numerator, &denominator)) &&
                numerator != 0 && denominator != 0)
            {
                frameRateNumerator_ = numerator;
                frameRateDenominator_ = denominator;
            }
        }
        meanBitRate_ = MFGetAttributeUINT32(type, MF_MT_AVG_BITRATE, meanBitRate_);
        return S_OK;
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcEncoder::GetInputCurrentType(DWORD stream, IMFMediaType** type)
    {
        RETURN_HR_IF_NULL(E_POINTER, type);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        const std::lock_guard lock(mutex_);
        RETURN_HR_IF(MF_E_TRANSFORM_TYPE_NOT_SET, !inputType_);
        return inputType_.CopyTo(type);
    }

    IFACEMETHODIMP HevcEncoder::GetOutputCurrentType(DWORD stream, IMFMediaType** type)
    {
        RETURN_HR_IF_NULL(E_POINTER, type);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        const std::lock_guard lock(mutex_);
        RETURN_HR_IF(MF_E_TRANSFORM_TYPE_NOT_SET, !outputType_);
        return outputType_.CopyTo(type);
    }

    IFACEMETHODIMP HevcEncoder::GetInputStatus(DWORD stream, DWORD* flags)
    {
        RETURN_HR_IF_NULL(E_POINTER, flags);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        const std::lock_guard lock(mutex_);
        *flags = output_.empty() ? MFT_INPUT_STATUS_ACCEPT_DATA : 0;
        return S_OK;
    }

    IFACEMETHODIMP HevcEncoder::GetOutputStatus(DWORD* flags)
    {
        RETURN_HR_IF_NULL(E_POINTER, flags);
        const std::lock_guard lock(mutex_);
        *flags = output_.empty() ? 0 : MFT_OUTPUT_STATUS_SAMPLE_READY;
        return S_OK;
    }

    IFACEMETHODIMP HevcEncoder::SetOutputBounds(LONGLONG, LONGLONG)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::ProcessEvent(DWORD, IMFMediaEvent*)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR)
    try
    {
        const std::lock_guard lock(mutex_);
        switch (message)
        {
        case MFT_MESSAGE_COMMAND_FLUSH:
            // Pictures in flight are dropped; with intra-only coding none are held back.
            output_.clear();
            times_.clear();
            draining_ = false;
            return S_OK;
        case MFT_MESSAGE_COMMAND_DRAIN:
            draining_ = true;
            return S_OK;
        case MFT_MESSAGE_NOTIFY_BEGIN_STREAMING:
        case MFT_MESSAGE_NOTIFY_START_OF_STREAM:
            RETURN_HR_IF(MF_E_TRANSFORM_TYPE_NOT_SET, !inputType_ || !outputType_);
            if (encoder_ == nullptr)
            {
                OpenEncoder();
            }
            return S_OK;
        default:
            return S_OK;
        }
    }
    catch (...)
    {
        return CaughtResult();
    }

    void HevcEncoder::OpenEncoder()
    {
        CloseEncoder();
        param_ = x265_param_alloc();
        THROW_IF_NULL_ALLOC(param_);
        // Tiles (Windows' HEIF encoder sends 512 x 512 ones, several at once): "ultrafast" saves a 12-megapixel
        // photo in about 2 s instead of 4 s with "faster", at the same PSNR and 10 % more bytes.
        const bool tile = uint64_t{width_} * height_ <= 1024u * 1024u;
        const char* preset = tile ? "ultrafast" : speed_ >= 67 ? "medium" : "fast";
        THROW_HR_IF(E_FAIL, x265_param_default_preset(param_, preset, "zerolatency") != 0);
        param_->logLevel = X265_LOG_NONE;
        if (std::min(width_, height_) < 32)
        {
            // The fast presets' 32 x 32 coding tree blocks would not fit.
            param_->maxCUSize = 16;
            param_->minCUSize = 8;
        }
        if (tile)
        {
            // Small pictures, such as the 512 x 512 tiles Windows' HEIF encoder sends to several encoders
            // at once, are encoded on the calling thread; per-encoder thread pools would only compete.
            strcpy_s(param_->numaPools, "none");
            param_->bEnableWavefront = 0;
        }
        param_->sourceWidth = static_cast<int>(width_);
        param_->sourceHeight = static_cast<int>(height_);
        param_->internalCsp = X265_CSP_I420;
        param_->fpsNum = frameRateNumerator_;
        param_->fpsDenom = frameRateDenominator_;
        // Pictures are output as soon as they are encoded: no B pictures, no lookahead (zerolatency).
        param_->bOpenGOP = 0;
        param_->bframes = 0;
        param_->bRepeatHeaders = 1;
        param_->bAnnexB = 1;
        param_->bEmitInfoSEI = 0;
        param_->bEmitHRDSEI = 0;
        const uint32_t mode = RateControlMode();
        if (mode == eAVEncCommonRateControlMode_Quality || meanBitRate_ == 0)
        {
            // Stills: every picture intra-coded unless a GOP size asks otherwise.
            param_->keyframeMax = gop_ != 0 ? static_cast<int>(gop_) : 1;
            param_->rc.rateControlMode = qp_ != 0 ? X265_RC_CQP : X265_RC_CRF;
            param_->rc.qp = std::clamp(static_cast<int>(std::min(qp_, 51u)) + QpOffset(), 0, 51);
            param_->rc.rfConstant = QualityToCrf(quality_);
        }
        else
        {
            // Video at a bit rate: x265's GOP length unless one is given.
            if (gop_ != 0)
            {
                param_->keyframeMax = static_cast<int>(gop_);
            }
            const int kbps = static_cast<int>(std::max(meanBitRate_ / 1000, 1u));
            param_->rc.rateControlMode = X265_RC_ABR;
            param_->rc.bitrate = kbps;
            if (mode == eAVEncCommonRateControlMode_CBR || mode == eAVEncCommonRateControlMode_PeakConstrainedVBR ||
                mode == eAVEncCommonRateControlMode_LowDelayVBR)
            {
                param_->rc.vbvMaxBitrate = kbps;
                param_->rc.vbvBufferSize = kbps; // one second
            }
        }
        param_->keyframeMin = param_->keyframeMax == 1 ? 1 : 0;
        param_->vui.bEnableVideoSignalTypePresentFlag = 1;
        param_->vui.videoFormat = 5; // unspecified
        param_->vui.bEnableVideoFullRangeFlag = fullRange_ ? 1 : 0;
        // Windows' HEIF encoder labels its full-range input BT.601 but converts with BT.709 coefficients
        // (measured: 51 dB PSNR decoded as BT.709, 38 dB as BT.601), so full range is signalled as BT.709.
        const uint32_t matrix = fullRange_ ? MFVideoTransferMatrix_BT709 : matrix_;
        if (matrix != 0)
        {
            param_->vui.bEnableColorDescriptionPresentFlag = 1;
            param_->vui.matrixCoeffs = MatrixCode(matrix);
            param_->vui.colorPrimaries = 2;
            param_->vui.transferCharacteristics = 2;
        }
        THROW_HR_IF(E_FAIL, x265_param_apply_profile(param_, "main") != 0);
        encoder_ = x265_encoder_open(param_);
        THROW_HR_IF(E_FAIL, encoder_ == nullptr);

        // The parameter sets, for whoever reads them from the output type.
        x265_nal* nals = nullptr;
        uint32_t count = 0;
        if (x265_encoder_headers(encoder_, &nals, &count) >= 0 && count > 0)
        {
            std::vector<uint8_t> header;
            for (uint32_t i = 0; i < count; ++i)
            {
                header.insert(header.end(), nals[i].payload, nals[i].payload + nals[i].sizeBytes);
            }
            (void)outputType_->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header.data(), static_cast<UINT32>(header.size()));
        }
        TraceLoggingWrite(g_parityProvider, "HevcEncoderOpened", TraceLoggingUInt32(width_, "Width"),
                          TraceLoggingUInt32(height_, "Height"), TraceLoggingUInt32(quality_, "Quality"),
                          TraceLoggingUInt32(qp_, "QP"), TraceLoggingInt32(param_->rc.qp, "EncodedQP"),
                          TraceLoggingFloat64(param_->rc.rfConstant, "Crf"),
                          TraceLoggingString(preset, "Preset"));
    }

    // Windows' HEIF encoder sends stills as full range labelled BT.601, with a GOP of 1 and quality-based
    // rate control.
    bool HevcEncoder::IsWindowsHeifInput() const noexcept
    {
        return fullRange_ && matrix_ == MFVideoTransferMatrix_BT601 && gop_ == 1 &&
               RateControlMode() == eAVEncCommonRateControlMode_Quality;
    }

    uint32_t HevcEncoder::RateControlMode() const noexcept
    {
        if (rateControl_ >= 0)
        {
            return static_cast<uint32_t>(rateControl_);
        }
        // Not set: a bit rate on the output type means video, otherwise stills at a quality.
        return meanBitRate_ != 0 && qp_ == 0 ? eAVEncCommonRateControlMode_UnconstrainedVBR
                                             : eAVEncCommonRateControlMode_Quality;
    }

    void HevcEncoder::Collect(void* nalArray, uint32_t count, int64_t pts, bool keyFrame)
    {
        if (count == 0)
        {
            return;
        }
        const auto* nals = static_cast<const x265_nal*>(nalArray);
        size_t size = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            size += nals[i].sizeBytes;
        }
        ComPtr<IMFMediaBuffer> buffer;
        THROW_IF_FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(size), &buffer));
        BYTE* data = nullptr;
        THROW_IF_FAILED(buffer->Lock(&data, nullptr, nullptr));
        for (uint32_t i = 0; i < count; ++i)
        {
            std::memcpy(data, nals[i].payload, nals[i].sizeBytes);
            data += nals[i].sizeBytes;
        }
        THROW_IF_FAILED(buffer->Unlock());
        THROW_IF_FAILED(buffer->SetCurrentLength(static_cast<DWORD>(size)));
        ComPtr<IMFSample> sample;
        THROW_IF_FAILED(MFCreateSample(&sample));
        THROW_IF_FAILED(sample->AddBuffer(buffer.Get()));
        THROW_IF_FAILED(sample->SetUINT32(MFSampleExtension_CleanPoint, keyFrame ? TRUE : FALSE));
        if (const auto it = times_.find(pts); it != times_.end())
        {
            THROW_IF_FAILED(sample->SetSampleTime(it->second.first));
            THROW_IF_FAILED(sample->SetSampleDuration(it->second.second));
            times_.erase(it);
        }
        output_.push_back(std::move(sample));
    }

    void HevcEncoder::Encode(IMFSample* sample)
    {
        ComPtr<IMFMediaBuffer> buffer;
        THROW_IF_FAILED(sample->ConvertToContiguousBuffer(&buffer));

        // Prefer the 2-D view, which knows the real row pitch.
        ComPtr<IMF2DBuffer> buffer2d;
        ComPtr<IMF2DBuffer2> buffer2d2;
        BYTE* data = nullptr;
        LONG pitch = 0;
        size_t length = 0;
        bool locked2d = false;
        if (SUCCEEDED(buffer.As(&buffer2d2)))
        {
            BYTE* start = nullptr;
            DWORD size = 0;
            if (SUCCEEDED(buffer2d2->Lock2DSize(MF2DBuffer_LockFlags_Read, &data, &pitch, &start, &size)))
            {
                locked2d = true;
                buffer2d = buffer2d2;
                length = size - static_cast<size_t>(data - start);
            }
        }
        if (!locked2d && SUCCEEDED(buffer.As(&buffer2d)) && SUCCEEDED(buffer2d->Lock2D(&data, &pitch)))
        {
            // No size from IMF2DBuffer: a buffer of the type's layout is all it can be.
            locked2d = true;
            length = static_cast<size_t>(std::abs(pitch)) * height_ * 3 / 2;
        }
        if (!locked2d)
        {
            DWORD maximum = 0;
            DWORD current = 0;
            THROW_IF_FAILED(buffer->Lock(&data, &maximum, &current));
            length = current;
            const UINT32 stride = MFGetAttributeUINT32(inputType_.Get(), MF_MT_DEFAULT_STRIDE, width_);
            pitch = static_cast<LONG>(stride);
        }
        const auto unlock = wil::scope_exit([&] {
            if (locked2d)
            {
                (void)buffer2d->Unlock2D();
            }
            else
            {
                (void)buffer->Unlock();
            }
        });
        THROW_HR_IF(MF_E_INVALIDMEDIATYPE, pitch < static_cast<LONG>(width_)); // bottom-up is not supported
        const size_t lumaSize = static_cast<size_t>(pitch) * height_;
        const bool nv12 = inputSubtype_ == MFVideoFormat_NV12;
        const size_t needed = nv12 ? lumaSize + static_cast<size_t>(pitch) * (height_ / 2)
                                   : lumaSize + 2 * static_cast<size_t>(pitch / 2) * (height_ / 2);
        THROW_HR_IF(E_INVALIDARG, length < needed);

        x265_picture picture;
        x265_picture_init(param_, &picture);
        picture.colorSpace = X265_CSP_I420;
        picture.bitDepth = 8;
        picture.planes[0] = data;
        picture.stride[0] = pitch;
        std::vector<uint8_t> chroma;
        if (nv12)
        {
            const uint32_t chromaWidth = width_ / 2;
            const uint32_t chromaHeight = height_ / 2;
            chroma.resize(size_t{chromaWidth} * chromaHeight * 2);
            uint8_t* u = chroma.data();
            uint8_t* v = u + size_t{chromaWidth} * chromaHeight;
            for (uint32_t y = 0; y < chromaHeight; ++y)
            {
                const uint8_t* row = data + lumaSize + static_cast<size_t>(pitch) * y;
                for (uint32_t x = 0; x < chromaWidth; ++x)
                {
                    u[size_t{y} * chromaWidth + x] = row[2 * x];
                    v[size_t{y} * chromaWidth + x] = row[2 * x + 1];
                }
            }
            picture.planes[1] = u;
            picture.planes[2] = v;
            picture.stride[1] = picture.stride[2] = static_cast<int>(chromaWidth);
        }
        else
        {
            const size_t chromaPlane = static_cast<size_t>(pitch / 2) * (height_ / 2);
            uint8_t* first = data + lumaSize;
            uint8_t* second = first + chromaPlane;
            const bool yv12 = inputSubtype_ == MFVideoFormat_YV12;
            picture.planes[1] = yv12 ? second : first;
            picture.planes[2] = yv12 ? first : second;
            picture.stride[1] = picture.stride[2] = pitch / 2;
        }
        std::vector<uint8_t> luma;
        if (IsWindowsHeifInput())
        {
            // Windows' HEIF encoder converts RGB with coefficients that add up to 255/256, so its luma from 128
            // up is 1 low, which would darken a picture at every save.
            luma.resize(size_t{width_} * height_);
            for (uint32_t y = 0; y < height_; ++y)
            {
                const uint8_t* source = data + static_cast<size_t>(pitch) * y;
                std::transform(source, source + width_, luma.data() + size_t{width_} * y, [](uint8_t code) {
                    return static_cast<uint8_t>(code >= 128 && code < 255 ? code + 1 : code);
                });
            }
            picture.planes[0] = luma.data();
            picture.stride[0] = static_cast<int>(width_);
        }
        LONGLONG time = 0;
        LONGLONG duration = 0;
        (void)sample->GetSampleTime(&time);
        (void)sample->GetSampleDuration(&duration);
        picture.pts = nextPts_++;
        if (forceKeyFrame_)
        {
            picture.sliceType = X265_TYPE_IDR;
            forceKeyFrame_ = false;
        }
        times_[picture.pts] = {time, duration};

        x265_picture encoded;
        x265_picture_init(param_, &encoded);
        x265_nal* nals = nullptr;
        uint32_t count = 0;
        const int result = x265_encoder_encode(encoder_, &nals, &count, &picture, &encoded);
        THROW_HR_IF(E_FAIL, result < 0);
        Collect(nals, count, encoded.pts, IS_X265_TYPE_I(encoded.sliceType));
    }

    IFACEMETHODIMP HevcEncoder::ProcessInput(DWORD stream, IMFSample* sample, DWORD flags)
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, sample);
        RETURN_HR_IF(MF_E_INVALIDSTREAMNUMBER, stream != 0);
        RETURN_HR_IF(E_INVALIDARG, flags != 0);
        const std::lock_guard lock(mutex_);
        RETURN_HR_IF(MF_E_TRANSFORM_TYPE_NOT_SET, !inputType_ || !outputType_);
        RETURN_HR_IF(MF_E_NOTACCEPTING, !output_.empty());
        if (encoder_ == nullptr)
        {
            OpenEncoder();
        }
        draining_ = false;
        const ULONGLONG start = GetTickCount64();
        Encode(sample);
        TraceLoggingWrite(g_parityProvider, "HevcEncoderPicture", TraceLoggingUInt32(width_, "Width"),
                          TraceLoggingUInt32(height_, "Height"),
                          TraceLoggingUInt64(GetTickCount64() - start, "Milliseconds"));
        return S_OK;
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcEncoder::ProcessOutput(DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER* buffers,
                                              DWORD* status)
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, buffers);
        RETURN_HR_IF_NULL(E_POINTER, status);
        RETURN_HR_IF(E_INVALIDARG, count != 1 || flags != 0);
        *status = 0;
        buffers[0].dwStatus = 0;
        const std::lock_guard lock(mutex_);
        RETURN_HR_IF(MF_E_TRANSFORM_TYPE_NOT_SET, !inputType_ || !outputType_);
        if (output_.empty() && draining_ && encoder_ != nullptr)
        {
            // Pictures the encoder still holds (none with the zero-latency settings).
            x265_nal* nals = nullptr;
            uint32_t nalCount = 0;
            x265_picture encoded;
            x265_picture_init(param_, &encoded);
            while (output_.empty() && x265_encoder_encode(encoder_, &nals, &nalCount, nullptr, &encoded) > 0)
            {
                Collect(nals, nalCount, encoded.pts, IS_X265_TYPE_I(encoded.sliceType));
            }
        }
        if (output_.empty())
        {
            draining_ = false;
            return MF_E_TRANSFORM_NEED_MORE_INPUT;
        }
        RETURN_HR_IF(E_INVALIDARG, buffers[0].pSample != nullptr); // the encoder provides samples
        buffers[0].pSample = output_.front().Detach();
        output_.pop_front();
        return S_OK;
    }
    catch (...)
    {
        return CaughtResult();
    }

    IFACEMETHODIMP HevcEncoder::IsSupported(const GUID* api)
    {
        RETURN_HR_IF_NULL(E_POINTER, api);
        return IsKnownApi(*api) ? S_OK : E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::IsModifiable(const GUID* api)
    {
        RETURN_HR_IF_NULL(E_POINTER, api);
        return IsKnownApi(*api) ? S_OK : E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::GetParameterRange(const GUID* api, VARIANT* minimum, VARIANT* maximum, VARIANT* step)
    {
        RETURN_HR_IF_NULL(E_POINTER, api);
        RETURN_HR_IF_NULL(E_POINTER, minimum);
        RETURN_HR_IF_NULL(E_POINTER, maximum);
        RETURN_HR_IF_NULL(E_POINTER, step);
        if (*api == CODECAPI_AVEncCommonQuality || *api == CODECAPI_AVEncCommonQualityVsSpeed ||
            *api == CODECAPI_AVEncVideoEncodeQP)
        {
            minimum->vt = maximum->vt = step->vt = VT_UI4;
            minimum->ulVal = 0;
            maximum->ulVal = *api == CODECAPI_AVEncVideoEncodeQP ? 51 : 100;
            step->ulVal = 1;
            return S_OK;
        }
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::GetParameterValues(const GUID*, VARIANT**, ULONG*)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::GetDefaultValue(const GUID*, VARIANT*)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::GetValue(const GUID* api, VARIANT* setting)
    {
        RETURN_HR_IF_NULL(E_POINTER, api);
        RETURN_HR_IF_NULL(E_POINTER, setting);
        const std::lock_guard lock(mutex_);
        uint32_t result = 0;
        if (*api == CODECAPI_AVEncVideoEncodeQP)
        {
            setting->vt = VT_UI8;
            setting->ullVal = qp_;
            return S_OK;
        }
        if (*api == CODECAPI_AVEncCommonQuality)
        {
            result = quality_;
        }
        else if (*api == CODECAPI_AVEncCommonQualityVsSpeed)
        {
            result = speed_;
        }
        else if (*api == CODECAPI_AVEncCommonMeanBitRate)
        {
            result = meanBitRate_;
        }
        else if (*api == CODECAPI_AVEncMPVGOPSize)
        {
            result = gop_;
        }
        else if (*api == CODECAPI_AVEncCommonRateControlMode)
        {
            result = RateControlMode();
        }
        else if (*api == CODECAPI_AVEncMPVDefaultBPictureCount || *api == CODECAPI_AVEncVideoForceKeyFrame ||
                 *api == CODECAPI_AVLowLatencyMode)
        {
            result = 0;
        }
        else
        {
            return E_NOTIMPL;
        }
        setting->vt = VT_UI4;
        setting->ulVal = result;
        return S_OK;
    }

    IFACEMETHODIMP HevcEncoder::SetValue(const GUID* api, VARIANT* setting)
    {
        RETURN_HR_IF_NULL(E_POINTER, api);
        RETURN_HR_IF_NULL(E_POINTER, setting);
        uint32_t number = 0;
        bool numeric = ToUInt32(*setting, number);
        if (*api == CODECAPI_AVEncVideoEncodeQP && setting->vt == VT_UI8)
        {
            // Packed: bits 0-15 the default QP, 16-31 the QP of I pictures, which is all this encoder makes.
            const uint32_t intra = static_cast<uint32_t>((setting->ullVal >> 16) & 0xFFFF);
            number = intra != 0 ? intra : static_cast<uint32_t>(setting->ullVal & 0xFFFF);
            numeric = true;
        }
        TraceLoggingWrite(g_parityProvider, "HevcEncoderSetting", TraceLoggingGuid(*api, "Api"),
                          TraceLoggingUInt32(number, "Value"));
        RETURN_HR_IF(E_NOTIMPL, !IsKnownApi(*api));
        RETURN_HR_IF(E_INVALIDARG, !numeric);
        const std::lock_guard lock(mutex_);
        bool restart = false;
        if (*api == CODECAPI_AVEncCommonQuality)
        {
            RETURN_HR_IF(E_INVALIDARG, number > 100);
            quality_ = number;
            qp_ = 0;
            restart = true;
        }
        else if (*api == CODECAPI_AVEncCommonQualityVsSpeed)
        {
            RETURN_HR_IF(E_INVALIDARG, number > 100);
            speed_ = number;
            restart = true;
        }
        else if (*api == CODECAPI_AVEncVideoEncodeQP)
        {
            RETURN_HR_IF(E_INVALIDARG, number > 51);
            qp_ = number;
            restart = true;
        }
        else if (*api == CODECAPI_AVEncCommonMeanBitRate)
        {
            meanBitRate_ = number;
            restart = true;
        }
        else if (*api == CODECAPI_AVEncCommonRateControlMode)
        {
            RETURN_HR_IF(E_INVALIDARG, number > eAVEncCommonRateControlMode_GlobalLowDelayVBR);
            rateControl_ = static_cast<int>(number);
            restart = true;
        }
        else if (*api == CODECAPI_AVEncMPVGOPSize)
        {
            gop_ = number;
            restart = true;
        }
        else if (*api == CODECAPI_AVEncVideoForceKeyFrame)
        {
            forceKeyFrame_ = number != 0;
        }
        // B pictures and low-latency mode need nothing: the encoder never makes B pictures.

        // Settings that x265 takes only when it starts apply from the next picture: the encoder restarts
        // with them, which with intra-only pictures loses nothing.
        if (restart && encoder_ != nullptr && output_.empty())
        {
            CloseEncoder();
        }
        return S_OK;
    }

    IFACEMETHODIMP HevcEncoder::RegisterForEvent(const GUID*, LONG_PTR)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::UnregisterForEvent(const GUID*)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::SetAllDefaults()
    {
        const std::lock_guard lock(mutex_);
        quality_ = 90;
        qp_ = 0;
        speed_ = 50;
        return S_OK;
    }

    IFACEMETHODIMP HevcEncoder::SetValueWithNotify(const GUID* api, VARIANT* setting, GUID** changed, ULONG* count)
    {
        RETURN_HR_IF_NULL(E_POINTER, changed);
        RETURN_HR_IF_NULL(E_POINTER, count);
        *changed = nullptr;
        *count = 0;
        return SetValue(api, setting);
    }

    IFACEMETHODIMP HevcEncoder::SetAllDefaultsWithNotify(GUID** changed, ULONG* count)
    {
        RETURN_HR_IF_NULL(E_POINTER, changed);
        RETURN_HR_IF_NULL(E_POINTER, count);
        *changed = nullptr;
        *count = 0;
        return SetAllDefaults();
    }

    IFACEMETHODIMP HevcEncoder::GetAllSettings(IStream*)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::SetAllSettings(IStream*)
    {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP HevcEncoder::SetAllSettingsWithNotify(IStream*, GUID**, ULONG*)
    {
        return E_NOTIMPL;
    }
}
