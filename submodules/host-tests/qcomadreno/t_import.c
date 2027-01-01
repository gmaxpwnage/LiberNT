/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The graphics block loses memory of a program as soon as the program itself loses it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#define __dsb(Type)
#define _ARM64_BARRIER_SY 15
#include "drivers/directx/qcomadreno/memory.c"
#include "drivers/directx/qcomadreno/client.c"
#include "drivers/directx/qcomadreno/qcomadreno.c"
#include <libernt/drivers/userpages.h>
#include <libernt/drivers/directx/renderermemory.h>
#include <hostrt.h>

#define SURFACE         0x7f0000000000ULL
#define SURFACE_FRAME   0xa4406
#define PADDING_FRAME   0x1234
#define PAGES           4

typedef struct _PAGES_MDL
{
    MDL Mdl;
    PFN_NUMBER Frames[PAGES + 1];
} PAGES_MDL;

static DRIVER_OBJECT Driver;
static DEVICE_OBJECT Device, Parent;
static ADR_ADAPTER *Adapter;
static ULONG Program, OtherProgram;
static PEPROCESS Current = (PEPROCESS)&Program;
/* The callbacks for unmapped pages and for the memory of a program */
static struct
{
    PCALLBACK_FUNCTION Function;
    PVOID Context;
} Listeners[2];
static ULONG Flushes, Unlocks;
static BOOLEAN UnmapWhileLocking, Busy;

ULONG __cdecl DbgPrint(PCSTR Format, ...) { return 0; }
PEPROCESS NTAPI PsGetCurrentProcess(VOID) { return Current; }
VOID NTAPI KeStackAttachProcess(PKPROCESS Process, PKAPC_STATE State) { }
VOID NTAPI KeUnstackDetachProcess(PKAPC_STATE State) { }

NTSTATUS NTAPI IoCreateDevice(PDRIVER_OBJECT Owner, ULONG Size, PUNICODE_STRING Name, DEVICE_TYPE Type,
                              ULONG Characteristics, BOOLEAN Exclusive, PDEVICE_OBJECT *Created)
{
    Device.DeviceExtension = Adapter = calloc(1, Size);
    *Created = &Device;
    return STATUS_SUCCESS;
}

PDEVICE_OBJECT NTAPI IoAttachDeviceToDeviceStack(PDEVICE_OBJECT Source, PDEVICE_OBJECT Target) { return Target; }
NTSTATUS NTAPI IoCreateSymbolicLink(PUNICODE_STRING Link, PUNICODE_STRING Name) { return STATUS_SUCCESS; }

NTSTATUS NTAPI ExCreateCallback(PCALLBACK_OBJECT *Callback, POBJECT_ATTRIBUTES Attributes, BOOLEAN Create,
                                BOOLEAN Multiple)
{
    static const UNICODE_STRING Names[] = { RTL_CONSTANT_STRING(USER_PAGES_CALLBACK),
                                            RTL_CONSTANT_STRING(RENDERER_MEMORY_CALLBACK) };
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Names); ++Index)
    {
        if (Attributes->ObjectName->Length == Names[Index].Length &&
            !memcmp(Attributes->ObjectName->Buffer, Names[Index].Buffer, Names[Index].Length))
            break;
    }
    HOST_CHECK_MSG(Index < RTL_NUMBER_OF(Names), "the wrong callback");
    if (Index == RTL_NUMBER_OF(Names))
        return STATUS_OBJECT_NAME_NOT_FOUND;
    HOST_CHECK_MSG(Create && Multiple, "the order of the two drivers' starts matters");
    *Callback = (PCALLBACK_OBJECT)&Listeners[Index];
    return STATUS_SUCCESS;
}

PVOID NTAPI ExRegisterCallback(PCALLBACK_OBJECT Callback, PCALLBACK_FUNCTION Function, PVOID Context)
{
    ULONG Index = Callback == (PCALLBACK_OBJECT)&Listeners[1];

    Listeners[Index].Function = Function;
    Listeners[Index].Context = Context;
    return &Listeners[Index];
}

PVOID NTAPI MmAllocateContiguousMemorySpecifyCache(SIZE_T Bytes, PHYSICAL_ADDRESS Low, PHYSICAL_ADDRESS High,
                                                   PHYSICAL_ADDRESS Boundary, MEMORY_CACHING_TYPE Type)
{
    return aligned_alloc(PAGE_SIZE, Bytes);
}

VOID NTAPI MmFreeContiguousMemorySpecifyCache(PVOID Address, SIZE_T Bytes, MEMORY_CACHING_TYPE Type) { free(Address); }

PHYSICAL_ADDRESS NTAPI MmGetPhysicalAddress(PVOID Address)
{
    PHYSICAL_ADDRESS Physical;

    Physical.QuadPart = (LONGLONG)(ULONG_PTR)Address;
    return Physical;
}

PMDL NTAPI MmAllocatePagesForMdlEx(PHYSICAL_ADDRESS Low, PHYSICAL_ADDRESS High, PHYSICAL_ADDRESS Skip, SIZE_T Bytes,
                                   MEMORY_CACHING_TYPE Caching, ULONG Flags)
{
    PAGES_MDL *Pages = calloc(1, sizeof(*Pages));

    ULONG Index;

    HOST_CHECK(Bytes <= PAGES * PAGE_SIZE);
    Pages->Mdl.ByteCount = (ULONG)Bytes;
    for (Index = 0; Index < BYTES_TO_PAGES(Bytes); ++Index)
        Pages->Frames[Index] = PADDING_FRAME + Index;
    return &Pages->Mdl;
}

PMDL NTAPI IoAllocateMdl(PVOID Address, ULONG Length, BOOLEAN Secondary, BOOLEAN Charge, PIRP Irp)
{
    PAGES_MDL *Pages = calloc(1, sizeof(*Pages));

    HOST_CHECK(Length <= PAGES * PAGE_SIZE);
    Pages->Mdl.StartVa = Address;
    Pages->Mdl.ByteCount = Length;
    return &Pages->Mdl;
}

VOID NTAPI MmFreePagesFromMdl(PMDL Mdl) { }
VOID NTAPI MmUnmapLockedPages(PVOID Address, PMDL Mdl) { }

PVOID NTAPI MmMapLockedPagesSpecifyCache(PMDL Mdl, KPROCESSOR_MODE Mode, MEMORY_CACHING_TYPE Caching, PVOID Address,
                                         ULONG BugCheck, ULONG Priority)
{
    return Mdl;
}

VOID NTAPI IoFreeMdl(PMDL Mdl) { free(Mdl); }

static VOID Unmap(PEPROCESS Process, ULONG64 Address, ULONG Length)
{
    USER_PAGES_UNMAPPED Range = { Process, (ULONG_PTR)Address, Length };

    if (Listeners[0].Function)
        Listeners[0].Function(Listeners[0].Context, &Range, NULL);
}

static ULONG64 Usage(PVOID Process)
{
    RENDERER_MEMORY_QUESTION Question = { Process, 0 };

    if (Listeners[1].Function)
        Listeners[1].Function(Listeners[1].Context, &Question, NULL);
    return Question.Usage;
}

VOID NTAPI MmProbeAndLockPages(PMDL Mdl, KPROCESSOR_MODE Mode, LOCK_OPERATION Operation)
{
    ULONG Index;

    HOST_CHECK(Mode == UserMode && Operation == IoWriteAccess);
    for (Index = 0; Index < BYTES_TO_PAGES(Mdl->ByteCount); ++Index)
        MmGetMdlPfnArray(Mdl)[Index] = SURFACE_FRAME + ((ULONG_PTR)Mdl->StartVa - (ULONG_PTR)SURFACE) / PAGE_SIZE + Index;
    if (UnmapWhileLocking)
        Unmap((PEPROCESS)&Program, SURFACE, PAGES * PAGE_SIZE);
}

VOID NTAPI MmUnlockPages(PMDL Mdl) { ++Unlocks; }

VOID AdrQueueInitialize(PADR_QUEUE Queue)
{
    RtlZeroMemory(Queue, sizeof(*Queue));
    InitializeListHead(&Queue->Jobs);
    InitializeListHead(&Queue->Waiters);
}

VOID AdrQueueFlush(PADR_ADAPTER Owner, PADR_QUEUE Queue) { ++Flushes; }

NTSTATUS AdrWait(PADR_ADAPTER Owner, PADR_QUEUE Queue, ULONG Fence, ULONG Milliseconds, BOOLEAN Interruptible)
{
    return Busy ? STATUS_THREAD_IS_TERMINATING : STATUS_SUCCESS;
}

/* The page that the graphics block reaches at an address, or 0 */
static ULONG64 Reached(PADR_CLIENT Client, ULONG64 Address)
{
    PADR_TABLE Table = Client->Queue.Space.Root;
    ULONG Level;

    for (Level = 0; Table && Level < ADR_LEVELS - 1; ++Level)
        Table = Table->Child[AdrTableIndex(Address, Level)];
    if (!Table || !(Table->Entries[AdrTableIndex(Address, ADR_LEVELS - 1)] & 1))
        return 0;
    return (Table->Entries[AdrTableIndex(Address, ADR_LEVELS - 1)] & 0xfffffffff000ULL) >> PAGE_SHIFT;
}

static BOOLEAN ReachesSurface(PADR_CLIENT Client, const QCOM_ADRENO_BO *Bo)
{
    ULONG64 At, Frame;

    for (At = 0; At < Bo->Size; At += PAGE_SIZE)
    {
        Frame = Reached(Client, Bo->GpuAddress + At);
        if (Frame >= SURFACE_FRAME && Frame < SURFACE_FRAME + PAGES)
            return TRUE;
    }
    return FALSE;
}

static PADR_CLIENT Open(VOID)
{
    static FILE_OBJECT File;
    PIRP Irp = HostAllocateIrp(1);

    IoGetCurrentIrpStackLocation(Irp)->FileObject = &File;
    File.FsContext = NULL;
    HOST_CHECK(NT_SUCCESS(AdrCreate(&Device, Irp)));
    return File.FsContext;
}

static NTSTATUS Import(PADR_CLIENT Client, QCOM_ADRENO_BO *Bo, ULONG First, ULONG Count, ULONG Padding)
{
    *Bo = (QCOM_ADRENO_BO){ .Size = Count * PAGE_SIZE, .CpuAddress = SURFACE + First * PAGE_SIZE,
                            .Flags = QCOM_ADRENO_BO_COHERENT, .Padding = Padding };
    return AdrBufferCreate(Adapter, Client, Bo, TRUE);
}

/* A program sees what it allocated itself: an imported surface already counts with the allocations of Windows */
static VOID TestUsage(PADR_CLIENT Client)
{
    QCOM_ADRENO_BO First = { .Size = 3 * PAGE_SIZE }, Second = { .Size = PAGE_SIZE }, Surface;
    PADR_CLIENT SecondClient = Open();

    HOST_CHECK(!Usage(&Program));
    HOST_CHECK(NT_SUCCESS(AdrBufferCreate(Adapter, Client, &First, FALSE)));
    HOST_CHECK(NT_SUCCESS(AdrBufferCreate(Adapter, SecondClient, &Second, FALSE)));
    HOST_CHECK_MSG(Usage(&Program) == First.Size + Second.Size, "the program's use is %llu",
                   (unsigned long long)Usage(&Program));
    HOST_CHECK_MSG(!Usage(&OtherProgram), "another program's memory counts");
    HOST_CHECK(NT_SUCCESS(Import(Client, &Surface, 0, PAGES, 0)));
    HOST_CHECK_MSG(Usage(&Program) == First.Size + Second.Size, "an imported surface counts twice");
    HOST_CHECK(NT_SUCCESS(AdrBufferClose(Adapter, Client, Surface.Handle)));
    HOST_CHECK(NT_SUCCESS(AdrBufferClose(Adapter, Client, First.Handle)));
    HOST_CHECK_MSG(Usage(&Program) == Second.Size, "closed memory still counts");
    HOST_CHECK(NT_SUCCESS(AdrBufferClose(Adapter, SecondClient, Second.Handle)));
    HOST_CHECK(!Usage(&Program));
}

int main(void)
{
    QCOM_ADRENO_BO Bo, Other, Again;
    PADR_CLIENT Client;
    ULONG Before;

    HOST_CHECK(NT_SUCCESS(AdrAddDevice(&Driver, &Parent)));
    Adapter->KernelMdl = calloc(1, sizeof(MDL) + (ADR_KERNEL_SIZE / PAGE_SIZE) * sizeof(PFN_NUMBER));
    Adapter->KernelMdl->ByteCount = ADR_KERNEL_SIZE;
    Adapter->Kernel = calloc(1, ADR_KERNEL_SIZE);
    Adapter->Coherent = TRUE;
    Client = Open();

    HOST_CHECK(NT_SUCCESS(Import(Client, &Bo, 0, PAGES, PAGE_SIZE)));
    HOST_CHECK(Reached(Client, Bo.GpuAddress) == SURFACE_FRAME);
    HOST_CHECK(Reached(Client, Bo.GpuAddress + 3 * PAGE_SIZE) == SURFACE_FRAME + 3);
    HOST_CHECK(Reached(Client, Bo.GpuAddress + 4 * PAGE_SIZE) == PADDING_FRAME);

    Unmap((PEPROCESS)&OtherProgram, SURFACE, PAGES * PAGE_SIZE);
    Unmap((PEPROCESS)&Program, SURFACE - PAGE_SIZE, PAGE_SIZE);
    Unmap((PEPROCESS)&Program, SURFACE + PAGES * PAGE_SIZE, PAGE_SIZE);
    HOST_CHECK_MSG(Reached(Client, Bo.GpuAddress) == SURFACE_FRAME &&
                   Reached(Client, Bo.GpuAddress + 3 * PAGE_SIZE) == SURFACE_FRAME + 3, "somebody else's unmapping counts");

    Before = Flushes;
    Unmap((PEPROCESS)&Program, SURFACE, PAGES * PAGE_SIZE);
    HOST_CHECK_MSG(!ReachesSurface(Client, &Bo), "freed memory can still be reached");
    HOST_CHECK_MSG(Reached(Client, Bo.GpuAddress) == PADDING_FRAME, "work on a lost surface faults");
    HOST_CHECK_MSG(Flushes > Before, "the old translations stay in use");

    HOST_CHECK(NT_SUCCESS(Import(Client, &Other, 1, 2, 0)));
    Unmap((PEPROCESS)&Program, SURFACE + 2 * PAGE_SIZE, 2 * PAGE_SIZE);
    HOST_CHECK_MSG(!ReachesSurface(Client, &Other), "a partly unmapped surface can still be reached");

    UnmapWhileLocking = TRUE;
    HOST_CHECK_MSG(!NT_SUCCESS(Import(Client, &Again, 0, PAGES, 0)), "memory that went away meanwhile was imported");
    UnmapWhileLocking = FALSE;

    HOST_CHECK(NT_SUCCESS(Import(Client, &Again, 0, PAGES, 0)));
    Busy = TRUE;
    Client->Queue.Submitted = 1;
    HOST_CHECK(NT_SUCCESS(AdrBufferClose(Adapter, Client, Again.Handle)));
    HOST_CHECK(!IsListEmpty(&Client->Closed));
    Unmap((PEPROCESS)&Program, SURFACE, PAGES * PAGE_SIZE);
    HOST_CHECK_MSG(!ReachesSurface(Client, &Again), "a closed surface in use can still be reached");
    Busy = FALSE;
    Client->Queue.Finished = 1;
    AdrFreeClosedBuffers(Adapter, Client);
    HOST_CHECK(IsListEmpty(&Client->Closed));
    Unmap((PEPROCESS)&Program, SURFACE, PAGES * PAGE_SIZE);
    HOST_CHECK_MSG(!Reached(Client, Again.GpuAddress), "a freed buffer was mapped again");

    Before = Unlocks;
    HOST_CHECK(NT_SUCCESS(AdrBufferClose(Adapter, Client, Bo.Handle)));
    HOST_CHECK(NT_SUCCESS(AdrBufferClose(Adapter, Client, Other.Handle)));
    HOST_CHECK_MSG(Unlocks == Before + 2, "pages stay pinned");
    TestUsage(Client);
    return HOST_CHECK_DONE();
}
