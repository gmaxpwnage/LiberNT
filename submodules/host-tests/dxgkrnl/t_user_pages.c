/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Drivers that pinned pages of a program hear that it lost them before the pages are used again
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/directx/dxgkrnl/vidmm.c"
#include "drivers/directx/dxgkrnl/vidmm_worker_drain_core.c"
#include "drivers/directx/dxgkrnl/dma.c"
#include "drivers/directx/dxgkrnl/sync.c"
#include "drivers/directx/dxgkrnl/adapter.c"
#include <libernt/drivers/userpages.h>
#include <hostrt.h>

#define ADDRESS     ((PVOID)0x7f0000012000ULL)
#define BYTES       (3 * PAGE_SIZE)

static ULONG OwnerProcess, OtherProcess, CallbackObject;
static PEPROCESS Current = (PEPROCESS)&OtherProcess;
static ULONG Unmaps, Told, Frees;
static PVOID PoolPages;

PEPROCESS NTAPI PsGetCurrentProcess(VOID) { return Current; }
VOID NTAPI KeStackAttachProcess(PKPROCESS Process, PKAPC_STATE ApcState) { Current = (PEPROCESS)Process; }
VOID NTAPI KeUnstackDetachProcess(PKAPC_STATE ApcState) { Current = (PEPROCESS)&OtherProcess; }

NTSTATUS NTAPI ExCreateCallback(PCALLBACK_OBJECT *Callback, POBJECT_ATTRIBUTES Attributes, BOOLEAN Create,
                                BOOLEAN Multiple)
{
    HOST_CHECK(Create && Multiple);
    *Callback = (PCALLBACK_OBJECT)&CallbackObject;
    return STATUS_SUCCESS;
}

VOID NTAPI MmUnmapLockedPages(PVOID Address, PMDL Mdl)
{
    HOST_CHECK(Address == ADDRESS && Current == (PEPROCESS)&OwnerProcess);
    ++Unmaps;
}

VOID NTAPI ExNotifyCallback(PCALLBACK_OBJECT Callback, PVOID Argument1, PVOID Argument2)
{
    const USER_PAGES_UNMAPPED *Range = Argument1;

    HOST_CHECK(Callback == (PCALLBACK_OBJECT)&CallbackObject && !Argument2);
    HOST_CHECK_MSG(Range->Process == (PEPROCESS)&OwnerProcess, "the wrong program");
    HOST_CHECK_MSG(Range->Address == (ULONG_PTR)PAGE_ALIGN(ADDRESS) && Range->Length == BYTES, "the wrong range");
    HOST_CHECK_MSG(Unmaps == Told + 1, "the program can still pin the pages");
    ++Told;
}

VOID NTAPI ExFreePoolWithTag(PVOID Memory, ULONG Tag)
{
    if (Memory == PoolPages)
    {
        HOST_CHECK_MSG(Told == Unmaps, "the pages are used again and nobody was told");
        ++Frees;
        return;
    }
    free(Memory);
}

static PMDL Describe(VOID)
{
    PMDL Mdl = calloc(1, sizeof(MDL) + 4 * sizeof(PFN_NUMBER));

    Mdl->ByteCount = BYTES;
    return Mdl;
}

VOID NTAPI IoFreeMdl(PMDL Mdl) { free(Mdl); }

static PDXGKVMM_USER_MAPPING Map(VOID)
{
    PDXGKVMM_USER_MAPPING Mapping = calloc(1, sizeof(*Mapping));

    Mapping->MapBase = Mapping->Address = ADDRESS;
    Mapping->Mdl = Describe();
    Mapping->Process = (PEPROCESS)&OwnerProcess;
    return Mapping;
}

static VOID Check(PCSTR What, ULONG Count)
{
    HOST_CHECK_MSG(Unmaps == Count, What);
    HOST_CHECK_MSG(Told == Count, What);
    Told = Unmaps;
}

int main(void)
{
    static DXGKVMM_ALLOCATION Allocation;
    static DXGKRNL_CONTEXT Context;
    static DXGKRNL_SYNC_OBJECT Fence;
    PDXGKRNL_FENCE_STORAGE_PAGE Page = calloc(1, sizeof(*Page));
    PDXGKP_PHYSICAL_MAPPING Mapping = calloc(1, sizeof(*Mapping));
    PDXGK_MAPMEM_ENTRY Entry = calloc(1, sizeof(*Entry));

    PoolPages = aligned_alloc(PAGE_SIZE, BYTES);
    HOST_CHECK(NT_SUCCESS(DxgkVidMmInitializeUserPages()));
    DxgkpVidMmDestroyUserMappingStorage(Map());
    Check("a stale mapping", 1);

    KeInitializeMutex(&Allocation.UserModeLock, 0);
    InitializeListHead(&Allocation.UserModeMappingList);
    InsertTailList(&Allocation.UserModeMappingList, &Map()->Entry);
    HOST_CHECK(NT_SUCCESS(DxgkpVidMmUnmapAllocationUserProcess(&Allocation, (PEPROCESS)&OwnerProcess, TRUE, TRUE)));
    HOST_CHECK(IsListEmpty(&Allocation.UserModeMappingList));
    Check("a mapping of an allocation", 2);

    Context.RenderRingKernel = PoolPages;
    Context.RenderRingUser = ADDRESS;
    Context.RenderRingMdl = Describe();
    Context.RenderRingProcess = (PEPROCESS)&OwnerProcess;
    DxgkContextRenderTeardown(&Context);
    Check("a command ring", 3);

    InitializeListHead(&Page->Link);
    Page->KernelVa = PoolPages;
    Page->UserVa = ADDRESS;
    Page->Mdl = Describe();
    Page->UserProcess = (PEPROCESS)&OwnerProcess;
    DxgkpFenceStorageFreePage(Page, NULL);
    Check("a page of fences", 4);

    Fence.MonitoredValueKernelVa = PoolPages;
    Fence.MonitoredValueUserVa = ADDRESS;
    Fence.MonitoredValueMdl = Describe();
    Fence.MonitoredValueProcess = (PEPROCESS)&OwnerProcess;
    DxgkpSyncReleaseMonitoredPage(&Fence);
    Check("a fence of its own", 5);

    Entry->Kind = DxgkMapMemoryMdl;
    Entry->Process = (PEPROCESS)&OwnerProcess;
    Entry->BaseAddress = ADDRESS;
    Entry->Mdl = Describe();
    DxgkpFreeMapMemoryEntry(Entry);
    Check("memory that a miniport mapped", 6);

    Mapping->Kind = DxgkpPhysicalMappingMdl;
    Mapping->Process = (PEPROCESS)&OwnerProcess;
    Mapping->BaseAddress = ADDRESS;
    Mapping->MappingMdl = Describe();
    DxgkpFreePhysicalMapping(Mapping);
    Check("a view of a miniport's memory object", 7);
    HOST_CHECK(Frees == 3);
    return HOST_CHECK_DONE();
}
