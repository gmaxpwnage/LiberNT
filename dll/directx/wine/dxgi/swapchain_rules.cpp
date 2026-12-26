/*
 * PROJECT:     LiberNT DXGI
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Swap chain rules and frame statistics for the Direct3D 12 swap chain on Vulkan
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <dxgi1_6.h>
#include <new>
#if !defined(DXGKDDI_INTERFACE_VERSION) || DXGKDDI_INTERFACE_VERSION < 0xF003
#undef DXGKDDI_INTERFACE_VERSION
#define DXGKDDI_INTERFACE_VERSION 0xF003
#endif
#include <d3dkmthk.h>
#include "swapchain_rules.h"

struct dxgi_frame_statistics
{
    SRWLOCK lock;
    DxgiFrameStatistics frames;
};

extern "C" struct dxgi_frame_statistics *dxgi_frame_statistics_create(void)
{
    dxgi_frame_statistics *statistics = new (std::nothrow) dxgi_frame_statistics;

    if (!statistics)
        return NULL;
    InitializeSRWLock(&statistics->lock);
    statistics->frames.Start(true);
    return statistics;
}

extern "C" void dxgi_frame_statistics_destroy(struct dxgi_frame_statistics *statistics)
{
    delete statistics;
}

extern "C" void dxgi_frame_statistics_add_present(struct dxgi_frame_statistics *statistics, UINT count, UINT interval)
{
    AcquireSRWLockExclusive(&statistics->lock);
    statistics->frames.Presented(count, true, interval);
    ReleaseSRWLockExclusive(&statistics->lock);
}

extern "C" HRESULT dxgi_frame_statistics_query(struct dxgi_frame_statistics *statistics, HWND window,
        DXGI_FRAME_STATISTICS *out)
{
    AcquireSRWLockExclusive(&statistics->lock);
    HRESULT hr = statistics->frames.Query(window, true, out);
    ReleaseSRWLockExclusive(&statistics->lock);
    return hr;
}

extern "C" HRESULT dxgi_check_resize(DXGI_SWAP_EFFECT effect, UINT current_flags, UINT count, DXGI_FORMAT format, UINT flags)
{
    return DxgiCheckResize(effect, current_flags, count, format, flags);
}

extern "C" HRESULT dxgi_check_present(const DXGI_SWAP_CHAIN_DESC1 *desc, BOOL first, UINT interval, UINT flags,
        const DXGI_PRESENT_PARAMETERS *parameters)
{
    return DxgiCheckPresent(*desc, !!first, interval, flags, parameters);
}

extern "C" HRESULT dxgi_check_background_color(const DXGI_RGBA *color)
{
    return DxgiCheckBackgroundColor(color);
}

extern "C" HRESULT dxgi_check_rotation(DXGI_SWAP_EFFECT effect, DXGI_MODE_ROTATION rotation)
{
    /* TODO: rotated buffers, refused as unsupported like those of a composition chain */
    return DxgiCheckRotation(effect, true, rotation);
}
