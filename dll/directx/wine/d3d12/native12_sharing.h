/*
 * PROJECT:     LiberNT Direct3D 12 runtime
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     What Direct3D 11 and 12 open of each other's shared resources, for every Direct3D 12 back end
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif193@gmail.com>
 */

#pragma once

#include "native12_shared.h"

static inline bool Native12NamedShareFormat(DXGI_FORMAT format)
{
    switch (format)
    {
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8X8_UNORM:
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case DXGI_FORMAT_R16_UNORM:
        case DXGI_FORMAT_R8_UNORM:
            return true;
        default:
            return false;
    }
}

static inline bool Native12SimultaneousShareFormat(DXGI_FORMAT format)
{
    if (Native12NamedShareFormat(format) || format == DXGI_FORMAT_R11G11B10_FLOAT) return true;
    return (format >= DXGI_FORMAT_R16G16B16A16_TYPELESS && format <= DXGI_FORMAT_R16G16B16A16_SINT)
            || (format >= DXGI_FORMAT_R10G10B10A2_TYPELESS && format <= DXGI_FORMAT_R10G10B10A2_UINT)
            || (format >= DXGI_FORMAT_R8G8B8A8_TYPELESS && format <= DXGI_FORMAT_R32_SINT)
            || (format >= DXGI_FORMAT_R8G8_TYPELESS && format <= DXGI_FORMAT_R8_SINT)
            || (format >= DXGI_FORMAT_B8G8R8A8_TYPELESS && format <= DXGI_FORMAT_B8G8R8X8_UNORM_SRGB)
            || (format >= DXGI_FORMAT_AYUV && format <= DXGI_FORMAT_Y216);
}

/* Direct3D 11 opens the single-level render targets of the formats it can share. */
static inline bool Native12OpenableByD3D11(const D3D12_RESOURCE_DESC *desc)
{
    const UINT flags = desc->Flags, target = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    const UINT refused = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE
            | D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER;

    if (desc->Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc->MipLevels != 1 || desc->SampleDesc.Count != 1)
        return false;
    if ((flags & (refused | target | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)
            & ~static_cast<UINT>(D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER)) == target
            && Native12NamedShareFormat(desc->Format))
        return true;
    return (flags & target) && (flags & D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS) && !(flags & refused)
            && !desc->SampleDesc.Quality && Native12SimultaneousShareFormat(desc->Format);
}

static inline D3D12_RESOURCE_FLAGS Native12OpenedFlags(UINT bind)
{
    UINT flags = 0;
    if (bind & D3D11_BIND_RENDER_TARGET) flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    if (bind & D3D11_BIND_DEPTH_STENCIL) flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    if (bind & D3D11_BIND_UNORDERED_ACCESS) flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (!(bind & D3D11_BIND_SHADER_RESOURCE) && (bind & D3D11_BIND_DEPTH_STENCIL))
        flags |= D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
    if (!(bind & D3D11_BIND_DEPTH_STENCIL)) flags |= D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    return static_cast<D3D12_RESOURCE_FLAGS>(flags);
}

static inline bool Native12DescribeOpenedTexture(const NativeSharedTextureData &data, D3D12_RESOURCE_DESC *desc)
{
    if (data.signature != native_shared_texture_signature || data.version != 1) return false;
    desc->Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc->Width = data.desc.Width;
    desc->Height = data.desc.Height;
    desc->DepthOrArraySize = static_cast<UINT16>(data.desc.ArraySize);
    desc->MipLevels = static_cast<UINT16>(data.desc.MipLevels);
    desc->Format = data.desc.Format;
    desc->SampleDesc = data.desc.SampleDesc;
    desc->Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc->Flags = Native12OpenedFlags(data.desc.BindFlags);
    return desc->Width && desc->Height && desc->DepthOrArraySize && desc->MipLevels && desc->SampleDesc.Count;
}

static inline bool Native12DescribeOpenedResource(const NativeSharedResourceData &data, D3D12_RESOURCE_DESC *desc)
{
    if (data.signature != native_shared_resource_signature || data.version != 1) return false;
    desc->Height = desc->DepthOrArraySize = desc->MipLevels = 1;
    desc->SampleDesc.Count = 1;
    desc->Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    switch (data.dimension)
    {
        case D3D11_RESOURCE_DIMENSION_BUFFER:
            desc->Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc->Width = data.desc.buffer.ByteWidth;
            desc->Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            desc->Flags = Native12OpenedFlags(data.desc.buffer.BindFlags) & ~D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
            break;
        case D3D11_RESOURCE_DIMENSION_TEXTURE1D:
            desc->Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE1D;
            desc->Width = data.desc.texture1d.Width;
            desc->DepthOrArraySize = static_cast<UINT16>(data.desc.texture1d.ArraySize);
            desc->MipLevels = static_cast<UINT16>(data.desc.texture1d.MipLevels);
            desc->Format = data.desc.texture1d.Format;
            desc->Flags = Native12OpenedFlags(data.desc.texture1d.BindFlags);
            break;
        case D3D11_RESOURCE_DIMENSION_TEXTURE3D:
            desc->Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
            desc->Width = data.desc.texture3d.Width;
            desc->Height = data.desc.texture3d.Height;
            desc->DepthOrArraySize = static_cast<UINT16>(data.desc.texture3d.Depth);
            desc->MipLevels = static_cast<UINT16>(data.desc.texture3d.MipLevels);
            desc->Format = data.desc.texture3d.Format;
            desc->Flags = Native12OpenedFlags(data.desc.texture3d.BindFlags);
            break;
        default:
            return false;
    }
    return desc->Width && desc->Height && desc->DepthOrArraySize && desc->MipLevels;
}
