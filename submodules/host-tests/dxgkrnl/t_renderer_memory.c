/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Memory of a renderer of its own counts as shared memory and as the use of its program
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/directx/dxgkrnl/adapter.c"
#include <hostrt.h>

#define MEGABYTE    (1024ULL * 1024)

static DXGKRNL_ADAPTER Adapter;
static DXGKRNL_MINIPORT_CONTEXT Miniport;
static ULONG Process, Asked;
static NTSTATUS Answer;

static NTSTATUS APIENTRY QueryInterface(PVOID Context, PQUERY_INTERFACE Query)
{
    PDXGK_RENDERER_MEMORY Memory = (PDXGK_RENDERER_MEMORY)Query->Interface;

    ++Asked;
    HOST_CHECK(Context == &Miniport && Query->DeviceUid == DISPLAY_ADAPTER_HW_ID);
    HOST_CHECK(RtlEqualMemory(Query->InterfaceType, &DXGK_RENDERER_MEMORY_GUID, sizeof(GUID)));
    HOST_CHECK(Query->Size == sizeof(*Memory) && Query->Version == DXGK_RENDERER_MEMORY_VERSION);
    HOST_CHECK(Query->InterfaceSpecificData == &Process);
    Memory->Shared = 1800 * MEGABYTE;
    Memory->Usage = 70 * MEGABYTE;
    return Answer;
}

static VOID Check(PCSTR What, ULONG64 Dedicated, ULONG64 Shared, ULONG64 Usage)
{
    D3DKMT_SEGMENTSIZEINFO Sizes = { 0 };
    DXGK_RENDERER_MEMORY Memory;

    Sizes.DedicatedVideoMemorySize = 5 * MEGABYTE;
    Sizes.DedicatedSystemMemorySize = 1850 * MEGABYTE;
    Sizes.SharedSystemMemorySize = 10 * MEGABYTE;
    DxgkQueryRendererMemory(&Adapter, (PEPROCESS)&Process, &Memory);
    DxgkShareRendererMemory(&Memory, &Sizes);
    HOST_CHECK_MSG(Sizes.DedicatedVideoMemorySize == 5 * MEGABYTE, What);
    HOST_CHECK_MSG(Sizes.DedicatedSystemMemorySize == Dedicated * MEGABYTE, What);
    HOST_CHECK_MSG(Sizes.SharedSystemMemorySize == Shared * MEGABYTE, What);
    HOST_CHECK_MSG(Memory.Usage == Usage * MEGABYTE, What);
}

int main(void)
{
    D3DKMT_SEGMENTSIZEINFO Sizes = { .DedicatedSystemMemorySize = MEGABYTE };
    DXGK_RENDERER_MEMORY Memory = { .Shared = 2 * MEGABYTE };

    Adapter.MiniportContext = &Miniport;
    Adapter.MiniportDeviceContext = &Miniport;
    Adapter.State = DxgkAdapterStateStarted;
    Miniport.InitData.s.Version = DXGKDDI_INTERFACE_VERSION_WDDM2_0;
    Check("a driver that cannot be asked", 1850, 10, 0);
    HOST_CHECK(!Asked);
    Miniport.InitData.s.DxgkDdiQueryInterface = QueryInterface;
    Check("a renderer of its own", 50, 1810, 70);
    HOST_CHECK(Asked == 1);
    Answer = STATUS_NOT_SUPPORTED;
    Check("a driver without one", 1850, 10, 0);
    HOST_CHECK(Asked == 2);

    DxgkShareRendererMemory(&Memory, &Sizes);
    HOST_CHECK_MSG(!Sizes.DedicatedSystemMemorySize && Sizes.SharedSystemMemorySize == MEGABYTE, "more than there is");
    return HOST_CHECK_DONE();
}
