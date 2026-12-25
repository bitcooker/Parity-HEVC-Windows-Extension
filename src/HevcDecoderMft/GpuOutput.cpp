// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "GpuOutput.h"

#include <d3d11_4.h>
#include <mferror.h>

#include <algorithm>
#include <new>

#include <wil/resource.h>
#include <wil/result.h>

using Microsoft::WRL::ComPtr;

namespace parity::mft
{
    namespace
    {
        // Textures the allocator may make, as needed: players hold a few at a time, but one that keeps
        // every picture must not stall the decoder, as it would not with system memory.
        constexpr DWORD kMaxSamples = 1024;
    }

    HRESULT GpuOutput::Create(IUnknown* manager, std::unique_ptr<GpuOutput>& output) noexcept
    {
        std::unique_ptr<GpuOutput> created(new (std::nothrow) GpuOutput());
        RETURN_IF_NULL_ALLOC(created);
        RETURN_HR_IF_EXPECTED(E_NOINTERFACE, FAILED(manager->QueryInterface(IID_PPV_ARGS(&created->manager_))));
        RETURN_IF_FAILED(created->manager_->OpenDeviceHandle(&created->handle_));
        RETURN_IF_FAILED(created->manager_->GetVideoService(created->handle_, IID_PPV_ARGS(&created->device_)));
        ComPtr<ID3D11VideoDevice> video;
        RETURN_HR_IF_EXPECTED(E_NOINTERFACE, FAILED(created->device_.As(&video)));
        // The decoder and the pipeline use the device from different threads.
        ComPtr<ID3D11Multithread> multithread;
        RETURN_IF_FAILED(created->device_.As(&multithread));
        multithread->SetMultithreadProtected(TRUE);
        created->device_->GetImmediateContext(&created->context_);
        created->external_ = {created->device_.Get(), &GpuOutput::Lock, &GpuOutput::Unlock, created.get()};
        output = std::move(created);
        return S_OK;
    }

    GpuOutput::~GpuOutput()
    {
        ResetAllocator();
        if (handle_ != nullptr)
        {
            (void)manager_->CloseDeviceHandle(handle_);
        }
    }

    void GpuOutput::Lock(void* context) noexcept
    {
        const auto* self = static_cast<GpuOutput*>(context);
        ComPtr<ID3D11Device> device;
        // A failure (the device was lost) surfaces as decoding errors.
        (void)self->manager_->LockDevice(self->handle_, IID_PPV_ARGS(&device), TRUE);
    }

    void GpuOutput::Unlock(void* context) noexcept
    {
        const auto* self = static_cast<GpuOutput*>(context);
        (void)self->manager_->UnlockDevice(self->handle_, FALSE);
    }

    HRESULT GpuOutput::Allocate(IMFMediaType* type, IMFAttributes* streamAttributes, IMFSample** sample) noexcept
    {
        if (!allocator_)
        {
            ComPtr<IMFVideoSampleAllocatorEx> allocator;
            RETURN_IF_FAILED(MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&allocator)));
            RETURN_IF_FAILED(allocator->SetDirectXManager(manager_.Get()));
            ComPtr<IMFAttributes> attributes;
            RETURN_IF_FAILED(MFCreateAttributes(&attributes, 3));
            // What the renderer asks for (shader input, usually); by default what decoders write.
            const UINT32 bind = MFGetAttributeUINT32(streamAttributes, MF_SA_D3D11_BINDFLAGS,
                                                     D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE);
            RETURN_IF_FAILED(attributes->SetUINT32(MF_SA_D3D11_BINDFLAGS, bind));
            RETURN_IF_FAILED(attributes->SetUINT32(
                MF_SA_D3D11_USAGE, MFGetAttributeUINT32(streamAttributes, MF_SA_D3D11_USAGE, D3D11_USAGE_DEFAULT)));
            UINT32 shared = 0;
            if (SUCCEEDED(streamAttributes->GetUINT32(MF_SA_D3D11_SHARED_WITHOUT_MUTEX, &shared)) && shared)
            {
                RETURN_IF_FAILED(attributes->SetUINT32(MF_SA_D3D11_SHARED_WITHOUT_MUTEX, shared));
            }
            const DWORD held = MFGetAttributeUINT32(streamAttributes, MF_SA_MINIMUM_OUTPUT_SAMPLE_COUNT, 0);
            RETURN_IF_FAILED(allocator->InitializeSampleAllocatorEx(1, std::max(kMaxSamples, held + 16),
                                                                    attributes.Get(), type));
            allocator_ = std::move(allocator);
        }
        return allocator_->AllocateSample(sample);
    }

    HRESULT GpuOutput::Copy(const hevc::DecodedFrame& frame, IMFSample* sample, uint32_t width,
                            uint32_t height) noexcept
    {
        ComPtr<IMFMediaBuffer> buffer;
        RETURN_IF_FAILED(sample->GetBufferByIndex(0, &buffer));
        ComPtr<IMFDXGIBuffer> dxgi;
        RETURN_IF_FAILED(buffer.As(&dxgi));
        ComPtr<ID3D11Texture2D> target;
        RETURN_IF_FAILED(dxgi->GetResource(IID_PPV_ARGS(&target)));
        UINT targetSlice = 0;
        RETURN_IF_FAILED(dxgi->GetSubresourceIndex(&targetSlice));

        D3D11_TEXTURE2D_DESC from{};
        frame.texture->GetDesc(&from);
        D3D11_TEXTURE2D_DESC to{};
        target->GetDesc(&to);
        if (from.Format != to.Format)
        {
            return S_FALSE;
        }
        // The visible area, rounded to even numbers as NV12 and P010 copies need.
        const D3D11_BOX box{frame.left & ~1u,
                            frame.top & ~1u,
                            0,
                            (frame.left & ~1u) + width,
                            (frame.top & ~1u) + height,
                            1};
        RETURN_HR_IF(E_UNEXPECTED, box.right > from.Width || box.bottom > from.Height || width > to.Width ||
                                       height > to.Height);
        Lock(this);
        const auto unlock = wil::scope_exit([this] { Unlock(this); });
        context_->CopySubresourceRegion(target.Get(), targetSlice, 0, 0, 0, frame.texture, frame.slice, &box);
        return S_OK;
    }

    void GpuOutput::ResetAllocator() noexcept
    {
        if (allocator_)
        {
            (void)allocator_->UninitializeSampleAllocator();
            allocator_.Reset();
        }
    }
}
