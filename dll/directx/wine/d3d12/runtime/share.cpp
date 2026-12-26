/*
 * PROJECT:     LiberNT Direct3D 12 runtime
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Kernel-mode fences and memory that other devices and processes open through NT handles
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#define WIN32_NO_STATUS
#include <windows.h>
#include <winternl.h>
#include <d3d12.h>
#include <d3d11.h>
#include <d3dkmthk.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <stddef.h>
#include <stdint.h>
#include <assert.h>
#include <drivers/directx/softgpu_2d_shared.h>
#include <wine/debug.h>

extern "C"
{
#include "d3d12_runtime.h"
}
#include "../native12_sharing.h"
#include "../../d3d11/nativeadapter.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d12);

struct d3d12_shared_device
{
    D3DKMT_HANDLE adapter;
    D3DKMT_HANDLE device;
};

static void d3d12_shared_device_close(struct d3d12_shared_device *device)
{
    if (device->device)
    {
        D3DKMT_DESTROYDEVICE destroy = {};

        destroy.hDevice = device->device;
        D3DKMTDestroyDevice(&destroy);
    }
    if (device->adapter)
    {
        D3DKMT_CLOSEADAPTER close = {};

        close.hAdapter = device->adapter;
        D3DKMTCloseAdapter(&close);
    }
    device->adapter = device->device = 0;
}

static HRESULT d3d12_shared_device_open(struct d3d12_shared_device *device, const LUID *luid)
{
    D3DKMT_CREATEDEVICE create = {};
    LUID render_luid = *luid;
    NTSTATUS status;
    HRESULT hr;

    device->adapter = device->device = 0;
    if (FAILED(hr = NativeOpenRenderAdapter(&render_luid, &device->adapter)))
        return hr;
    create.hAdapter = device->adapter;
    if (!NT_SUCCESS(status = D3DKMTCreateDevice(&create)))
    {
        d3d12_shared_device_close(device);
        return HRESULT_FROM_NT(status);
    }
    device->device = create.hDevice;
    return S_OK;
}

struct d3d12_runtime_shared_fence
{
    struct d3d12_shared_device kernel;
    D3DKMT_HANDLE sync;
    const volatile UINT64 *value;
    /* The value the watching thread waits to see exceeded. */
    LONG64 seen;
    d3d12_runtime_fence_changed changed;
    void *context;
    HANDLE event;
    HANDLE thread;
    DWORD thread_id;
    LONG stopped;
};

static void d3d12_shared_fence_free(struct d3d12_runtime_shared_fence *fence)
{
    if (fence->sync)
    {
        D3DKMT_DESTROYSYNCHRONIZATIONOBJECT destroy = {};

        destroy.hSyncObject = fence->sync;
        D3DKMTDestroySynchronizationObject(&destroy);
    }
    d3d12_shared_device_close(&fence->kernel);
    if (fence->event)
        CloseHandle(fence->event);
    if (fence->thread)
        CloseHandle(fence->thread);
    HeapFree(GetProcessHeap(), 0, fence);
}

static DWORD WINAPI d3d12_shared_fence_watch(void *context)
{
    struct d3d12_runtime_shared_fence *fence = static_cast<struct d3d12_runtime_shared_fence *>(context);
    UINT64 seen;

    for (;;)
    {
        D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU wait = {};
        UINT64 next;

        do
        {
            seen = *fence->value;
            InterlockedExchange64(&fence->seen, seen);
        } while (*fence->value != seen);
        fence->changed(fence->context);
        if (ReadAcquire(&fence->stopped))
            break;
        if (seen == UINT64_MAX)
            break;
        next = seen + 1;
        wait.hDevice = fence->kernel.device;
        wait.ObjectCount = 1;
        wait.ObjectHandleArray = &fence->sync;
        wait.FenceValueArray = &next;
        wait.hAsyncEvent = fence->event;
        if (!NT_SUCCESS(D3DKMTWaitForSynchronizationObjectFromCpu(&wait)))
            break;
        WaitForSingleObject(fence->event, INFINITE);
        if (ReadAcquire(&fence->stopped))
            break;
    }
    /* d3d12_runtime_destroy_shared_fence() called from the notification above leaves the memory to this thread. */
    if (ReadAcquire(&fence->stopped) == 2)
        d3d12_shared_fence_free(fence);
    return 0;
}

static HRESULT d3d12_shared_fence_alloc(const LUID *luid, d3d12_runtime_fence_changed changed, void *context,
        struct d3d12_runtime_shared_fence **out)
{
    struct d3d12_runtime_shared_fence *fence;
    HRESULT hr;

    if (!(fence = static_cast<struct d3d12_runtime_shared_fence *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
            sizeof(*fence)))))
        return E_OUTOFMEMORY;
    fence->changed = changed;
    fence->context = context;
    if (!(fence->event = CreateEventW(NULL, FALSE, FALSE, NULL)))
    {
        d3d12_shared_fence_free(fence);
        return E_OUTOFMEMORY;
    }
    if (FAILED(hr = d3d12_shared_device_open(&fence->kernel, luid)))
    {
        d3d12_shared_fence_free(fence);
        return hr;
    }
    *out = fence;
    return S_OK;
}

extern "C" HRESULT d3d12_runtime_create_shared_fence(const LUID *luid, UINT64 value, d3d12_runtime_fence_changed changed,
        void *context, struct d3d12_runtime_shared_fence **out)
{
    D3DKMT_CREATESYNCHRONIZATIONOBJECT2 create = {};
    struct d3d12_runtime_shared_fence *fence;
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = d3d12_shared_fence_alloc(luid, changed, context, &fence)))
        return hr;
    create.hDevice = fence->kernel.device;
    create.Info.Type = D3DDDI_MONITORED_FENCE;
    create.Info.Flags.Shared = 1;
    create.Info.Flags.NtSecuritySharing = 1;
    create.Info.Flags.NoGPUAccess = 1;
    create.Info.MonitoredFence.InitialFenceValue = value;
    if (!NT_SUCCESS(status = D3DKMTCreateSynchronizationObject2(&create)))
    {
        d3d12_shared_fence_free(fence);
        return HRESULT_FROM_NT(status);
    }
    fence->sync = create.hSyncObject;
    fence->value = static_cast<const volatile UINT64 *>(create.Info.MonitoredFence.FenceValueCPUVirtualAddress);
    *out = fence;
    return S_OK;
}

extern "C" HRESULT d3d12_runtime_open_shared_fence(const LUID *luid, HANDLE handle, d3d12_runtime_fence_changed changed,
        void *context, struct d3d12_runtime_shared_fence **out)
{
    D3DKMT_OPENSYNCOBJECTFROMNTHANDLE2 open = {};
    struct d3d12_runtime_shared_fence *fence;
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = d3d12_shared_fence_alloc(luid, changed, context, &fence)))
        return hr;
    open.hNtHandle = handle;
    open.hDevice = fence->kernel.device;
    open.Flags.Shared = 1;
    open.Flags.NtSecuritySharing = 1;
    open.Flags.NoGPUAccess = 1;
    /* The flag has to match the fence, which another runtime may have created. */
    if ((status = D3DKMTOpenSyncObjectFromNtHandle2(&open)) == STATUS_INVALID_PARAMETER)
    {
        open.Flags.NoGPUAccess = 0;
        status = D3DKMTOpenSyncObjectFromNtHandle2(&open);
    }
    if (!NT_SUCCESS(status) || !open.MonitoredFence.FenceValueCPUVirtualAddress)
    {
        fence->sync = NT_SUCCESS(status) ? open.hSyncObject : 0;
        d3d12_shared_fence_free(fence);
        return E_INVALIDARG;
    }
    fence->sync = open.hSyncObject;
    fence->value = static_cast<const volatile UINT64 *>(open.MonitoredFence.FenceValueCPUVirtualAddress);
    *out = fence;
    return S_OK;
}

extern "C" HRESULT d3d12_runtime_watch_shared_fence(struct d3d12_runtime_shared_fence *fence)
{
    assert(!fence->thread);
    if (!(fence->thread = CreateThread(NULL, 0, d3d12_shared_fence_watch, fence, CREATE_SUSPENDED, &fence->thread_id)))
        return HRESULT_FROM_WIN32(GetLastError());
    ResumeThread(fence->thread);
    return S_OK;
}

extern "C" void d3d12_runtime_destroy_shared_fence(struct d3d12_runtime_shared_fence *fence)
{
    if (fence->thread && GetCurrentThreadId() == fence->thread_id)
    {
        WriteRelease(&fence->stopped, 2);
        return;
    }
    WriteRelease(&fence->stopped, 1);
    if (fence->thread)
    {
        SetEvent(fence->event);
        WaitForSingleObject(fence->thread, INFINITE);
    }
    d3d12_shared_fence_free(fence);
}

extern "C" UINT64 d3d12_runtime_shared_fence_value(struct d3d12_runtime_shared_fence *fence)
{
    UINT64 value = *fence->value;

    /* A fence that went back wakes nobody, so the thread has to be told to wait for a lower value. */
    if (value < (UINT64)InterlockedCompareExchange64(&fence->seen, 0, 0))
        SetEvent(fence->event);
    return value;
}

extern "C" HRESULT d3d12_runtime_signal_shared_fence(struct d3d12_runtime_shared_fence *fence, UINT64 value)
{
    D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMCPU signal = {};
    NTSTATUS status;

    signal.hDevice = fence->kernel.device;
    signal.ObjectCount = 1;
    signal.ObjectHandleArray = &fence->sync;
    signal.FenceValueArray = &value;
    status = D3DKMTSignalSynchronizationObjectFromCpu(&signal);
    return NT_SUCCESS(status) ? S_OK : HRESULT_FROM_NT(status);
}

static void d3d12_shared_object_attributes(OBJECT_ATTRIBUTES *object, UNICODE_STRING *string,
        const SECURITY_ATTRIBUTES *attributes, const WCHAR *name)
{
    NTSTATUS (WINAPI *get_directory)(HANDLE *);
    HANDLE directory = NULL;

    if (name)
    {
        get_directory = reinterpret_cast<NTSTATUS (WINAPI *)(HANDLE *)>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "BaseGetNamedObjectDirectory"));
        if (get_directory)
            get_directory(&directory);
        RtlInitUnicodeString(string, name);
    }
    InitializeObjectAttributes(object, name ? string : NULL, attributes && attributes->bInheritHandle ? OBJ_INHERIT : 0,
            directory, attributes ? attributes->lpSecurityDescriptor : NULL);
}

static HRESULT d3d12_share_object(D3DKMT_HANDLE shared, const SECURITY_ATTRIBUTES *attributes, DWORD access,
        const WCHAR *name, HANDLE *out)
{
    OBJECT_ATTRIBUTES object;
    UNICODE_STRING string;
    HANDLE handle = NULL;
    NTSTATUS status;

    d3d12_shared_object_attributes(&object, &string, attributes, name);
    status = D3DKMTShareObjects(1, &shared, &object, access, &handle);
    if (status == STATUS_OBJECT_NAME_COLLISION)
        return DXGI_ERROR_NAME_ALREADY_EXISTS;
    if (!NT_SUCCESS(status))
        return HRESULT_FROM_NT(status);
    *out = handle;
    return S_OK;
}

extern "C" HRESULT d3d12_runtime_share_fence(struct d3d12_runtime_shared_fence *fence, const SECURITY_ATTRIBUTES *attributes,
        DWORD access, const WCHAR *name, HANDLE *out)
{
    return d3d12_share_object(fence->sync, attributes, access, name, out);
}

extern "C" HRESULT d3d12_runtime_open_shared_name(const WCHAR *name, DWORD access, HANDLE *out)
{
    D3DKMT_OPENSYNCOBJECTNTHANDLEFROMNAME sync = {};
    D3DKMT_OPENNTHANDLEFROMNAME open = {};
    OBJECT_ATTRIBUTES object;
    UNICODE_STRING string;
    NTSTATUS status;

    d3d12_shared_object_attributes(&object, &string, NULL, name);
    open.dwDesiredAccess = access;
    open.pObjAttrib = &object;
    if ((status = D3DKMTOpenNtHandleFromName(&open)) == STATUS_OBJECT_TYPE_MISMATCH)
    {
        sync.dwDesiredAccess = access;
        sync.pObjAttrib = &object;
        status = D3DKMTOpenSyncObjectNtHandleFromName(&sync);
        open.hNtHandle = sync.hNtHandle;
    }
    *out = NT_SUCCESS(status) ? open.hNtHandle : NULL;
    if (NT_SUCCESS(status))
        return S_OK;
    return status == STATUS_OBJECT_NAME_NOT_FOUND ? E_HANDLE : HRESULT_FROM_NT(status);
}

struct d3d12_runtime_shared_memory
{
    struct d3d12_shared_device kernel;
    D3DKMT_HANDLE resource;
    D3DKMT_HANDLE allocation;
    void *pointer;
};

extern "C" void d3d12_runtime_destroy_shared_memory(struct d3d12_runtime_shared_memory *memory)
{
    if (memory->pointer)
    {
        D3DKMT_UNLOCK unlock = {};

        unlock.hDevice = memory->kernel.device;
        unlock.NumAllocations = 1;
        unlock.phAllocations = &memory->allocation;
        D3DKMTUnlock(&unlock);
    }
    if (memory->resource)
    {
        D3DKMT_DESTROYALLOCATION destroy = {};

        destroy.hDevice = memory->kernel.device;
        destroy.hResource = memory->resource;
        D3DKMTDestroyAllocation(&destroy);
    }
    d3d12_shared_device_close(&memory->kernel);
    HeapFree(GetProcessHeap(), 0, memory);
}

static HRESULT d3d12_shared_memory_alloc(const LUID *luid, struct d3d12_runtime_shared_memory **out)
{
    struct d3d12_runtime_shared_memory *memory;
    HRESULT hr;

    if (!(memory = static_cast<struct d3d12_runtime_shared_memory *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
            sizeof(*memory)))))
        return E_OUTOFMEMORY;
    if (FAILED(hr = d3d12_shared_device_open(&memory->kernel, luid)))
    {
        d3d12_runtime_destroy_shared_memory(memory);
        return hr;
    }
    *out = memory;
    return S_OK;
}

static HRESULT d3d12_shared_memory_map(struct d3d12_runtime_shared_memory *memory)
{
    D3DKMT_LOCK lock = {};
    NTSTATUS status;

    lock.hDevice = memory->kernel.device;
    lock.hAllocation = memory->allocation;
    lock.Flags.IgnoreSync = 1;
    if (!NT_SUCCESS(status = D3DKMTLock(&lock)))
        return HRESULT_FROM_NT(status);
    memory->pointer = lock.pData;
    return S_OK;
}

extern "C" HRESULT d3d12_runtime_create_shared_memory(const LUID *luid, const struct d3d12_runtime_shared_desc *desc,
        struct d3d12_runtime_shared_memory **out, void **pointer)
{
    const D3D12_RESOURCE_DESC *resource = &desc->resource;
    struct d3d12_runtime_shared_memory *memory;
    SOFTGPU_SWD3D_ALLOCATION_DATA driver = {};
    struct d3d12_format_info format = {};
    D3DKMT_CREATEALLOCATION create = {};
    Native12SharedObjectData data = {};
    D3DDDI_ALLOCATIONINFO info = {};
    NTSTATUS status;
    HRESULT hr;

    if (!desc->byte_size || desc->byte_size > SOFTGPU_MAX_SWD3D_ALLOCATION_SIZE)
    {
        WARN("Cannot share %#I64x bytes.\n", desc->byte_size);
        return E_OUTOFMEMORY;
    }

    data.signature = native12_shared_object_signature;
    data.version = 1;
    data.type = desc->heap ? NATIVE12_SHARED_HEAP : NATIVE12_SHARED_RESOURCE;
    data.heap_properties = desc->heap_properties;
    data.heap_flags = desc->heap_flags;
    driver.Magic = SOFTGPU_SWD3D_ALLOCATION_MAGIC;
    driver.Version = SOFTGPU_SWD3D_ALLOCATION_VERSION;
    driver.ByteSize = static_cast<ULONG>(desc->byte_size);
    driver.Stride = desc->row_pitch ? desc->row_pitch : driver.ByteSize;
    driver.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    driver.Height = driver.SampleCount = driver.MipLevels = driver.ArraySize = driver.Depth = 1;
    if (desc->heap || resource->Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
    {
        driver.Width = desc->heap ? driver.ByteSize : static_cast<ULONG>(resource->Width);
        driver.BitsPerPixel = 8;
        driver.ResourceDimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    }
    else
    {
        if (!d3d12_format_get_info(resource->Format, &format))
            return E_INVALIDARG;
        driver.Width = static_cast<ULONG>(resource->Width);
        driver.Height = resource->Height;
        driver.BitsPerPixel = format.block_bytes * 8;
        driver.ResourceDimension = resource->Dimension;
        if (!desc->row_pitch)
            driver.ResourceDimension |= SOFTGPU_SWD3D_DIMENSION_PRIVATE;
        driver.Format = resource->Format;
        driver.SampleCount = resource->SampleDesc.Count;
        driver.SampleQuality = resource->SampleDesc.Quality;
        driver.MipLevels = resource->MipLevels;
        if (resource->Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D)
            driver.Depth = resource->DepthOrArraySize;
        else
            driver.ArraySize = resource->DepthOrArraySize;
    }
    if (desc->heap)
    {
        data.heap_size = desc->heap_size;
        data.heap_alignment = desc->heap_alignment;
    }
    else
    {
        data.resource = *resource;
        data.d3d11_openable = Native12OpenableByD3D11(resource);
        driver.BindFlags = Native12SharedBindFlags(resource->Flags);
    }

    if (FAILED(hr = d3d12_shared_memory_alloc(luid, &memory)))
        return hr;
    info.pPrivateDriverData = &driver;
    info.PrivateDriverDataSize = sizeof(driver);
    info.VidPnSourceId = D3DDDI_ID_UNINITIALIZED;
    create.hDevice = memory->kernel.device;
    create.pPrivateRuntimeData = &data;
    create.PrivateRuntimeDataSize = sizeof(data);
    create.NumAllocations = 1;
    create.pAllocationInfo = &info;
    create.Flags.CreateResource = 1;
    create.Flags.CreateShared = 1;
    create.Flags.NtSecuritySharing = 1;
    if (NT_SUCCESS(status = D3DKMTCreateAllocation(&create)))
    {
        memory->resource = create.hResource;
        memory->allocation = info.hAllocation;
        hr = d3d12_shared_memory_map(memory);
    }
    else
        hr = HRESULT_FROM_NT(status);
    if (FAILED(hr))
    {
        WARN("Failed to allocate %#I64x shared bytes, hr %#lx.\n", desc->byte_size, hr);
        d3d12_runtime_destroy_shared_memory(memory);
        return hr;
    }
    *out = memory;
    *pointer = memory->pointer;
    return S_OK;
}

static BOOL d3d12_shared_memory_describe(const void *data, UINT size, const SOFTGPU_SWD3D_ALLOCATION_DATA *driver,
        struct d3d12_runtime_shared_desc *desc)
{
    memset(desc, 0, sizeof(*desc));
    if (size == sizeof(Native12SharedObjectData))
    {
        const Native12SharedObjectData *object = static_cast<const Native12SharedObjectData *>(data);

        if (!Native12ValidSharedObject(*object))
            return FALSE;
        desc->heap = object->type == NATIVE12_SHARED_HEAP;
        desc->heap_properties = object->heap_properties;
        desc->heap_flags = object->heap_flags;
        desc->resource = object->resource;
        desc->heap_size = object->heap_size;
        desc->heap_alignment = object->heap_alignment;
        if (desc->heap && (!desc->heap_size || desc->heap_size > driver->ByteSize))
            return FALSE;
    }
    else
    {
        if (!(size == sizeof(NativeSharedResourceData)
                ? Native12DescribeOpenedResource(*static_cast<const NativeSharedResourceData *>(data), &desc->resource)
                : Native12DescribeOpenedTexture(*static_cast<const NativeSharedTextureData *>(data), &desc->resource)))
            return FALSE;
        desc->resource.Alignment = d3d12_resource_default_alignment(&desc->resource);
        desc->heap_properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        desc->heap_properties.CreationNodeMask = desc->heap_properties.VisibleNodeMask = 1;
        desc->heap_flags = D3D12_HEAP_FLAG_SHARED;
    }
    /* An allocation has whole pages. */
    desc->byte_size = (driver->ByteSize + 0xfff) & ~static_cast<UINT64>(0xfff);
    if (!desc->heap && d3d12_runtime_shared_picture(&desc->resource))
        desc->row_pitch = driver->Stride;
    return TRUE;
}

extern "C" HRESULT d3d12_runtime_open_shared_memory(const LUID *luid, HANDLE handle,
        struct d3d12_runtime_shared_desc *desc, struct d3d12_runtime_shared_memory **out, void **pointer)
{
    union
    {
        Native12SharedObjectData object;
        NativeProjectedTextureData texture;
        NativeSharedResourceData resource;
    } data;
    D3DKMT_QUERYRESOURCEINFOFROMNTHANDLE query = {};
    struct d3d12_runtime_shared_memory *memory;
    SOFTGPU_SWD3D_ALLOCATION_DATA driver = {};
    D3DKMT_OPENRESOURCEFROMNTHANDLE open = {};
    D3DDDI_OPENALLOCATIONINFO2 info = {};
    BYTE resource_data[64];
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = d3d12_shared_memory_alloc(luid, &memory)))
        return hr;
    query.hDevice = memory->kernel.device;
    query.hNtHandle = handle;
    status = D3DKMTQueryResourceInfoFromNtHandle(&query);
    if (!NT_SUCCESS(status) || query.NumAllocations != 1 || query.TotalPrivateDriverDataSize != sizeof(driver)
            || query.ResourcePrivateDriverDataSize > sizeof(resource_data)
            || (query.PrivateRuntimeDataSize != sizeof(data.object) && query.PrivateRuntimeDataSize != sizeof(data.texture)
            && query.PrivateRuntimeDataSize != sizeof(data.texture.texture)
            && query.PrivateRuntimeDataSize != sizeof(data.resource)))
    {
        d3d12_runtime_destroy_shared_memory(memory);
        return E_INVALIDARG;
    }

    memset(&data, 0, sizeof(data));
    open.hDevice = memory->kernel.device;
    open.hNtHandle = handle;
    open.NumAllocations = 1;
    open.pOpenAllocationInfo2 = &info;
    open.pPrivateRuntimeData = &data;
    open.PrivateRuntimeDataSize = query.PrivateRuntimeDataSize;
    open.pResourcePrivateDriverData = resource_data;
    open.ResourcePrivateDriverDataSize = query.ResourcePrivateDriverDataSize;
    open.pTotalPrivateDriverDataBuffer = &driver;
    open.TotalPrivateDriverDataBufferSize = sizeof(driver);
    if (!NT_SUCCESS(status = D3DKMTOpenResourceFromNtHandle(&open)))
    {
        d3d12_runtime_destroy_shared_memory(memory);
        return HRESULT_FROM_NT(status);
    }
    memory->resource = open.hResource;
    memory->allocation = info.hAllocation;
    if (open.hSyncObject)
    {
        D3DKMT_DESTROYSYNCHRONIZATIONOBJECT destroy = {};

        destroy.hSyncObject = open.hSyncObject;
        D3DKMTDestroySynchronizationObject(&destroy);
    }
    if (open.hKeyedMutex)
    {
        D3DKMT_DESTROYKEYEDMUTEX destroy = {};

        destroy.hKeyedMutex = open.hKeyedMutex;
        D3DKMTDestroyKeyedMutex(&destroy);
    }
    if (driver.Magic != SOFTGPU_SWD3D_ALLOCATION_MAGIC || driver.Version != SOFTGPU_SWD3D_ALLOCATION_VERSION
            || !d3d12_shared_memory_describe(&data, query.PrivateRuntimeDataSize, &driver, desc))
        hr = E_INVALIDARG;
    else
        hr = d3d12_shared_memory_map(memory);
    if (FAILED(hr))
    {
        d3d12_runtime_destroy_shared_memory(memory);
        return hr;
    }
    *out = memory;
    *pointer = memory->pointer;
    return S_OK;
}

extern "C" HRESULT d3d12_runtime_share_memory(struct d3d12_runtime_shared_memory *memory,
        const SECURITY_ATTRIBUTES *attributes, DWORD access, const WCHAR *name, HANDLE *handle)
{
    return d3d12_share_object(memory->resource, attributes, access, name, handle);
}
