/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Address space, buffers and submissions of each open of the render node
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "adreno.h"
#include <libernt/drivers/namedcallback.h>
#include <libernt/drivers/userpages.h>
#include <libernt/drivers/directx/renderermemory.h>
#include <pseh/pseh2.h>

#define ADR_CLIENT_BASE         0x80000000UL
#define ADR_CLIENT_PAGES        0x80000
#define ADR_MAX_BUFFER_SIZE     0x10000000
#define ADR_FIRST_BUFFERS       256
#define ADR_MAX_BUFFERS         65536
#define ADR_MAX_COMMAND_DWORDS  0xfffff
#define ADR_MAX_WAITING         256

typedef struct _ADR_BUFFER
{
    LIST_ENTRY Link;
    PMDL Mdl;
    PVOID UserAddress;
    ULONG GpuAddress;
    ULONG Size;
    ULONG Fence;
    BOOLEAN Imported;
    /* Of an imported buffer, under the lock of the imports */
    LIST_ENTRY ImportLink;
    struct _ADR_CLIENT *Client;
    ULONG_PTR Memory;
    ULONG Length;
    BOOLEAN Mapped;
    BOOLEAN Lost;
} ADR_BUFFER, *PADR_BUFFER;

typedef struct _ADR_CLIENT
{
    FAST_MUTEX Lock;
    PEPROCESS Process;
    ADR_QUEUE Queue;
    PADR_BUFFER *Buffer;
    LIST_ENTRY Closed;
    ULONG Capacity;
    RTL_BITMAP Pages;
    PULONG PageBits;
    PMDL Padding;
    /* Under the lock of the imports */
    LIST_ENTRY Link;
    LONG64 Allocated;
} ADR_CLIENT, *PADR_CLIENT;

static
VOID
AdrBufferRelease(
    _In_ PADR_BUFFER Buffer)
{
    if (Buffer->Imported)
    {
        MmUnlockPages(Buffer->Mdl);
        IoFreeMdl(Buffer->Mdl);
    }
    else
    {
        AdrFreePages(Buffer->Mdl);
    }
}

static
VOID
AdrImportAdd(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_CLIENT Client,
    _Inout_ PADR_BUFFER Buffer,
    _In_ ULONG_PTR Memory,
    _In_ ULONG Length)
{
    Buffer->Client = Client;
    Buffer->Memory = Memory;
    Buffer->Length = Length;
    ExAcquireFastMutex(&Adapter->ImportLock);
    InsertTailList(&Adapter->Imports, &Buffer->ImportLink);
    ExReleaseFastMutex(&Adapter->ImportLock);
}

/* The engine no longer reaches the memory when this returns */
static
VOID
AdrImportRemove(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_BUFFER Buffer)
{
    ExAcquireFastMutex(&Adapter->ImportLock);
    if (Buffer->Mapped)
    {
        AdrSpaceUnmap(&Buffer->Client->Queue.Space, Buffer->GpuAddress, Buffer->Size);
        AdrQueueFlush(Adapter, &Buffer->Client->Queue);
        Buffer->Mapped = FALSE;
    }
    RemoveEntryList(&Buffer->ImportLink);
    ExReleaseFastMutex(&Adapter->ImportLock);
}

/* The addresses are reserved, so this cannot fail */
static
VOID
AdrImportPad(
    _Inout_ PADR_BUFFER Buffer,
    _In_ ULONG Start,
    _In_ ULONG End)
{
    NTSTATUS Status;
    ULONG At;

    for (At = Start; At < End; At += PAGE_SIZE)
    {
        Status = AdrSpaceMap(&Buffer->Client->Queue.Space, Buffer->GpuAddress + At, Buffer->Client->Padding, 0,
                             PAGE_SIZE, ADR_PTE_READ_WRITE | ADR_PTE_COHERENT);
        ASSERT(NT_SUCCESS(Status));
        DBG_UNREFERENCED_LOCAL_VARIABLE(Status);
    }
}

/* A program lost memory that somebody else may get next. Work that still uses it goes on with the padding */
static
VOID
NTAPI
AdrMemoryUnmapped(
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    const USER_PAGES_UNMAPPED *Range = Argument1;
    PADR_ADAPTER Adapter = Context;
    PLIST_ENTRY Entry;
    PADR_BUFFER Buffer;

    UNREFERENCED_PARAMETER(Argument2);
    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);
    ExAcquireFastMutex(&Adapter->ImportLock);
    for (Entry = Adapter->Imports.Flink; Entry != &Adapter->Imports; Entry = Entry->Flink)
    {
        Buffer = CONTAINING_RECORD(Entry, ADR_BUFFER, ImportLink);
        if (Buffer->Lost || Buffer->Client->Process != Range->Process ||
            Buffer->Memory >= Range->Address + Range->Length || Range->Address >= Buffer->Memory + Buffer->Length)
        {
            continue;
        }
        Buffer->Lost = TRUE;
        if (!Buffer->Mapped)
            continue;
        AdrImportPad(Buffer, 0, Buffer->Length);
        AdrQueueFlush(Adapter, &Buffer->Client->Queue);
    }
    ExReleaseFastMutex(&Adapter->ImportLock);
}

/* Imported buffers belong to somebody who counts them already */
static
VOID
NTAPI
AdrTellMemory(
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    PRENDERER_MEMORY_QUESTION Question = Argument1;
    PADR_ADAPTER Adapter = Context;
    PLIST_ENTRY Entry;
    PADR_CLIENT Client;

    UNREFERENCED_PARAMETER(Argument2);
    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);
    ExAcquireFastMutex(&Adapter->ImportLock);
    for (Entry = Adapter->Clients.Flink; Entry != &Adapter->Clients; Entry = Entry->Flink)
    {
        Client = CONTAINING_RECORD(Entry, ADR_CLIENT, Link);
        if (Client->Process == Question->Process)
            Question->Usage += Client->Allocated;
    }
    ExReleaseFastMutex(&Adapter->ImportLock);
}

static
VOID
AdrCountMemory(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_CLIENT Client,
    _In_ LONG64 Change)
{
    ExAcquireFastMutex(&Adapter->ImportLock);
    Client->Allocated += Change;
    ExReleaseFastMutex(&Adapter->ImportLock);
}

static
NTSTATUS
AdrListen(
    _Inout_ PADR_ADAPTER Adapter,
    _In_z_ PCWSTR Name,
    _In_ PCALLBACK_FUNCTION Function,
    _Out_ PCALLBACK_OBJECT *Callback,
    _Out_ PVOID *Registration)
{
    NTSTATUS Status;

    Status = OpenNamedCallback(Name, Callback);
    if (!NT_SUCCESS(Status))
        return Status;
    *Registration = ExRegisterCallback(*Callback, Function, Adapter);
    if (*Registration)
        return STATUS_SUCCESS;
    ObDereferenceObject(*Callback);
    return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS
AdrWatchMemory(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    ExInitializeFastMutex(&Adapter->ImportLock);
    InitializeListHead(&Adapter->Clients);
    InitializeListHead(&Adapter->Imports);
    Status = AdrListen(Adapter, USER_PAGES_CALLBACK, AdrMemoryUnmapped, &Adapter->UnmapCallback,
                       &Adapter->UnmapRegistration);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = AdrListen(Adapter, RENDERER_MEMORY_CALLBACK, AdrTellMemory, &Adapter->MemoryCallback,
                       &Adapter->MemoryRegistration);
    if (!NT_SUCCESS(Status))
    {
        ExUnregisterCallback(Adapter->UnmapRegistration);
        ObDereferenceObject(Adapter->UnmapCallback);
    }
    return Status;
}

VOID
AdrForgetMemory(
    _Inout_ PADR_ADAPTER Adapter)
{
    ExUnregisterCallback(Adapter->MemoryRegistration);
    ObDereferenceObject(Adapter->MemoryCallback);
    ExUnregisterCallback(Adapter->UnmapRegistration);
    ObDereferenceObject(Adapter->UnmapCallback);
}

static
VOID
AdrBufferFree(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_CLIENT Client,
    _In_ PADR_BUFFER Buffer)
{
    if (Buffer->Imported)
    {
        AdrImportRemove(Adapter, Buffer);
    }
    else
    {
        AdrSpaceUnmap(&Client->Queue.Space, Buffer->GpuAddress, Buffer->Size);
        AdrQueueFlush(Adapter, &Client->Queue);
        AdrCountMemory(Adapter, Client, -(LONG64)Buffer->Size);
    }
    RtlClearBits(&Client->Pages, (Buffer->GpuAddress - ADR_CLIENT_BASE) >> PAGE_SHIFT, Buffer->Size >> PAGE_SHIFT);
    AdrBufferRelease(Buffer);
    ExFreePoolWithTag(Buffer, ADR_TAG);
}

/* Takes a buffer away from the program. Its memory stays until the engine is done with all the work that can use it */
static
VOID
AdrBufferRetire(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_CLIENT Client,
    _In_ PADR_BUFFER Buffer)
{
    KAPC_STATE ApcState;
    BOOLEAN Attach = PsGetCurrentProcess() != Client->Process;

    if (Buffer->UserAddress)
    {
        if (Attach)
            KeStackAttachProcess((PKPROCESS)Client->Process, &ApcState);
        MmUnmapLockedPages(Buffer->UserAddress, Buffer->Mdl);
        if (Attach)
            KeUnstackDetachProcess(&ApcState);
        Buffer->UserAddress = NULL;
    }
    /* The owner of imported memory may give it away as soon as the import is closed */
    if (Buffer->Imported)
        AdrWait(Adapter, &Client->Queue, Client->Queue.Submitted, MAXULONG, TRUE);
    Buffer->Fence = Client->Queue.Submitted;
    InsertTailList(&Client->Closed, &Buffer->Link);
}

static
VOID
AdrFreeClosedBuffers(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_CLIENT Client)
{
    PADR_BUFFER Buffer;

    while (!IsListEmpty(&Client->Closed))
    {
        Buffer = CONTAINING_RECORD(Client->Closed.Flink, ADR_BUFFER, Link);
        if (!Client->Queue.Closed && !Adapter->Failed && !AdrQueueReached(&Client->Queue, Buffer->Fence))
            break;
        RemoveEntryList(&Buffer->Link);
        AdrBufferFree(Adapter, Client, Buffer);
    }
}

static
NTSTATUS
AdrFindHandle(
    _Inout_ PADR_CLIENT Client,
    _Out_ PULONG Slot)
{
    PADR_BUFFER *Larger;
    ULONG Index, Capacity;

    for (Index = 0; Index < Client->Capacity; ++Index)
    {
        if (!Client->Buffer[Index])
        {
            *Slot = Index;
            return STATUS_SUCCESS;
        }
    }
    if (Client->Capacity == ADR_MAX_BUFFERS)
        return STATUS_INSUFFICIENT_RESOURCES;
    Capacity = Client->Capacity ? Client->Capacity * 2 : ADR_FIRST_BUFFERS;
    Larger = ExAllocatePoolZero(PagedPool, Capacity * sizeof(*Larger), ADR_TAG);
    if (!Larger)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (Client->Buffer)
    {
        RtlCopyMemory(Larger, Client->Buffer, Client->Capacity * sizeof(*Larger));
        ExFreePoolWithTag(Client->Buffer, ADR_TAG);
    }
    *Slot = Client->Capacity;
    Client->Buffer = Larger;
    Client->Capacity = Capacity;
    return STATUS_SUCCESS;
}

static
NTSTATUS
AdrBufferAllocate(
    _Inout_ PADR_BUFFER Buffer,
    _In_ MEMORY_CACHING_TYPE Caching)
{
    NTSTATUS Status = STATUS_SUCCESS;

    Buffer->Mdl = AdrAllocatePages(Buffer->Size, Caching);
    if (!Buffer->Mdl)
        return STATUS_INSUFFICIENT_RESOURCES;
    _SEH2_TRY
    {
        Buffer->UserAddress = MmMapLockedPagesSpecifyCache(Buffer->Mdl, UserMode, Caching, NULL, FALSE,
                                                           NormalPagePriority | MdlMappingNoExecute);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (NT_SUCCESS(Status) && !Buffer->UserAddress)
        Status = STATUS_INSUFFICIENT_RESOURCES;
    if (!NT_SUCCESS(Status))
        AdrFreePages(Buffer->Mdl);
    return Status;
}

static
NTSTATUS
AdrBufferImport(
    _Inout_ PADR_BUFFER Buffer,
    _In_ PVOID Memory,
    _In_ ULONG Length)
{
    NTSTATUS Status = STATUS_SUCCESS;

    Buffer->Mdl = IoAllocateMdl(Memory, Length, FALSE, FALSE, NULL);
    if (!Buffer->Mdl)
        return STATUS_INSUFFICIENT_RESOURCES;
    _SEH2_TRY
    {
        MmProbeAndLockPages(Buffer->Mdl, UserMode, IoWriteAccess);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        IoFreeMdl(Buffer->Mdl);
    return Status;
}

/* The program may lose the memory at any time, and then it must not become reachable */
static
NTSTATUS
AdrImportMap(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_CLIENT Client,
    _Inout_ PADR_BUFFER Buffer)
{
    NTSTATUS Status;

    Status = AdrSpaceReserve(&Client->Queue.Space, Buffer->GpuAddress, Buffer->Size);
    if (!NT_SUCCESS(Status))
        return Status;
    ExAcquireFastMutex(&Adapter->ImportLock);
    if (Buffer->Lost)
    {
        Status = STATUS_ACCESS_VIOLATION;
    }
    else
    {
        Status = AdrSpaceMap(&Client->Queue.Space, Buffer->GpuAddress, Buffer->Mdl, 0, Buffer->Length,
                             ADR_PTE_READ_WRITE | ADR_PTE_COHERENT);
        ASSERT(NT_SUCCESS(Status));
        AdrImportPad(Buffer, Buffer->Length, Buffer->Size);
        Buffer->Mapped = TRUE;
    }
    ExReleaseFastMutex(&Adapter->ImportLock);
    return Status;
}

static
NTSTATUS
AdrBufferCreate(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_CLIENT Client,
    _Inout_ PQCOM_ADRENO_BO Request,
    _In_ BOOLEAN Import)
{
    BOOLEAN Coherent = (Request->Flags & QCOM_ADRENO_BO_COHERENT) != 0;
    PADR_BUFFER Buffer;
    ULONG Slot, Page, Length;
    NTSTATUS Status;

    if (!Request->Size || Request->Size > ADR_MAX_BUFFER_SIZE || (Request->Flags & ~QCOM_ADRENO_BO_COHERENT) ||
        Request->Padding > (Import ? ADR_MAX_BUFFER_SIZE : 0) || Request->Reserved ||
        (Import && (!Coherent || (Request->CpuAddress & (PAGE_SIZE - 1)))) ||
        PsGetCurrentProcess() != Client->Process)
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (Client->Queue.Closed)
        return STATUS_DEVICE_NOT_READY;
    if (Coherent && !Adapter->Coherent)
        return STATUS_NOT_SUPPORTED;
    AdrFreeClosedBuffers(Adapter, Client);
    Status = AdrFindHandle(Client, &Slot);
    if (!NT_SUCCESS(Status))
        return Status;
    Buffer = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Buffer), ADR_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    Length = (ULONG)ROUND_TO_PAGES(Request->Size);
    Buffer->Size = (ULONG)ROUND_TO_PAGES(Request->Size + Request->Padding);
    Page = RtlFindClearBitsAndSet(&Client->Pages, Buffer->Size >> PAGE_SHIFT, 0);
    if (Page == MAXULONG)
    {
        ExFreePoolWithTag(Buffer, ADR_TAG);
        return STATUS_NO_MEMORY;
    }
    Buffer->GpuAddress = ADR_CLIENT_BASE + (Page << PAGE_SHIFT);
    Buffer->Imported = Import;
    if (Import)
    {
        AdrImportAdd(Adapter, Client, Buffer, (ULONG_PTR)Request->CpuAddress, Length);
        Status = AdrBufferImport(Buffer, (PVOID)(ULONG_PTR)Request->CpuAddress, Length);
    }
    else
    {
        Status = AdrBufferAllocate(Buffer, Coherent ? MmCached : MmWriteCombined);
    }
    if (!NT_SUCCESS(Status))
        goto Failed;
    if (Import)
        Status = AdrImportMap(Adapter, Client, Buffer);
    else
        Status = AdrSpaceMap(&Client->Queue.Space, Buffer->GpuAddress, Buffer->Mdl, 0, Length,
                             ADR_PTE_READ_WRITE | (Coherent ? ADR_PTE_COHERENT : 0));
    if (!NT_SUCCESS(Status))
    {
        if (Buffer->UserAddress)
            MmUnmapLockedPages(Buffer->UserAddress, Buffer->Mdl);
        AdrBufferRelease(Buffer);
        goto Failed;
    }
    Client->Buffer[Slot] = Buffer;
    if (!Import)
        AdrCountMemory(Adapter, Client, Buffer->Size);
    Request->Size = Buffer->Size;
    Request->GpuAddress = Buffer->GpuAddress;
    if (!Import)
        Request->CpuAddress = (ULONG64)(ULONG_PTR)Buffer->UserAddress;
    Request->Handle = Slot + 1;
    return STATUS_SUCCESS;

Failed:
    if (Import)
        AdrImportRemove(Adapter, Buffer);
    RtlClearBits(&Client->Pages, Page, Buffer->Size >> PAGE_SHIFT);
    ExFreePoolWithTag(Buffer, ADR_TAG);
    return Status;
}

static
NTSTATUS
AdrBufferClose(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_CLIENT Client,
    _In_ ULONG Handle)
{
    PADR_BUFFER Buffer;

    if (!Handle || Handle > Client->Capacity || !Client->Buffer[Handle - 1])
        return STATUS_INVALID_PARAMETER;
    Buffer = Client->Buffer[Handle - 1];
    Client->Buffer[Handle - 1] = NULL;
    AdrBufferRetire(Adapter, Client, Buffer);
    AdrFreeClosedBuffers(Adapter, Client);
    return STATUS_SUCCESS;
}

static
NTSTATUS
AdrNameShared(
    _Inout_ PADR_CLIENT Client,
    _In_reads_(Count) const ULONG *Handle,
    _In_ ULONG Count,
    _Out_writes_(Count) PPFN_NUMBER Shared)
{
    PADR_BUFFER Buffer;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    ExAcquireFastMutex(&Client->Lock);
    for (Index = 0; Index < Count && NT_SUCCESS(Status); ++Index)
    {
        Buffer = Handle[Index] && Handle[Index] <= Client->Capacity ? Client->Buffer[Handle[Index] - 1] : NULL;
        if (Buffer && Buffer->Imported)
            Shared[Index] = MmGetMdlPfnArray(Buffer->Mdl)[0];
        else
            Status = STATUS_INVALID_PARAMETER;
    }
    ExReleaseFastMutex(&Client->Lock);
    return Status;
}

static
NTSTATUS
AdrClientSubmit(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_CLIENT Client,
    _Inout_ PQCOM_ADRENO_SUBMIT Submit,
    _In_ ULONG Length)
{
    ULONG Index, Shared;
    PADR_JOB Job;
    NTSTATUS Status;

    if (!Submit->Count || Submit->Count > QCOM_ADRENO_MAX_COMMANDS ||
        Length < FIELD_OFFSET(QCOM_ADRENO_SUBMIT, Command) + Submit->Count * sizeof(QCOM_ADRENO_COMMAND))
    {
        return STATUS_INVALID_PARAMETER;
    }
    for (Index = 0; Index < Submit->Count; ++Index)
    {
        const QCOM_ADRENO_COMMAND *Command = &Submit->Command[Index];

        if ((Command->GpuAddress & (sizeof(ULONG) - 1)) || Command->GpuAddress < ADR_CLIENT_BASE ||
            Command->GpuAddress >= ADR_ADDRESS_LIMIT || !Command->Dwords ||
            Command->Dwords > ADR_MAX_COMMAND_DWORDS || Command->Reserved)
        {
            return STATUS_INVALID_PARAMETER;
        }
    }
    /* A program that is far ahead of the engine has to wait for it */
    Status = AdrWait(Adapter, &Client->Queue, Client->Queue.Submitted - ADR_MAX_WAITING, MAXULONG, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;
    Shared = min(Submit->SharedCount, QCOM_ADRENO_MAX_SHARED);
    Job = ExAllocatePoolWithTag(NonPagedPoolNx, FIELD_OFFSET(ADR_JOB, Command) +
                                Submit->Count * sizeof(Job->Command[0]) + Shared * sizeof(Job->Shared[0]), ADR_TAG);
    if (!Job)
        return STATUS_INSUFFICIENT_RESOURCES;
    Job->Count = Submit->Count;
    RtlCopyMemory(Job->Command, Submit->Command, Submit->Count * sizeof(Job->Command[0]));
    Job->SharedCount = Submit->SharedCount;
    Job->Shared = (PPFN_NUMBER)&Job->Command[Submit->Count];
    if (Shared)
        Status = AdrNameShared(Client, Submit->Shared, Shared, Job->Shared);
    /* Any processor may start the work, so what the program wrote has to be in memory now */
    __dsb(_ARM64_BARRIER_SY);
    if (NT_SUCCESS(Status))
        Status = AdrQueueSubmit(Adapter, &Client->Queue, Job, &Submit->Fence);
    if (!NT_SUCCESS(Status))
        ExFreePoolWithTag(Job, ADR_TAG);
    return Status;
}

static
NTSTATUS
AdrClientWaitShared(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_CLIENT Client,
    _In_ const QCOM_ADRENO_BO_WAIT *Request)
{
    PFN_NUMBER Memory;
    NTSTATUS Status;

    Status = AdrNameShared(Client, &Request->Handle, 1, &Memory);
    if (NT_SUCCESS(Status))
        Status = AdrWait(Adapter, &Client->Queue, Client->Queue.Submitted - ADR_MAX_WAITING, MAXULONG, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;
    return AdrWaitShared(Adapter, &Client->Queue, Memory, Request->Milliseconds, TRUE);
}

static
VOID
AdrQuery(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ PADR_CLIENT Client,
    _Out_ PQCOM_ADRENO_QUERY Query)
{
    ULONG High, Low;

    ExAcquireFastMutex(&Adapter->Lock);
    *Query = Adapter->Report;
    Query->ChipId = ADR_CHIP_ID;
    Query->GmemBase = ADR_GMEM_BASE;
    Query->GmemSize = ADR_GMEM_SIZE;
    Query->Submitted = Client->Queue.Submitted;
    Query->Completed = Client->Queue.Finished;
    Query->Interrupts = (ULONG)Adapter->Interrupts;
    Query->ClientRestarts = Client->Queue.Restarts;
    if (Adapter->Failed)
        Query->State = QcomAdrenoFailed;
    if (Query->State == QcomAdrenoReady && Adapter->PoweredDown)
    {
        Query->Timestamp = AdrReadTime(Adapter);
    }
    else if (Query->State == QcomAdrenoReady)
    {
        do
        {
            High = AdrGpuRead(Adapter, ADR_CP_ALWAYS_ON_COUNTER + 1);
            Low = AdrGpuRead(Adapter, ADR_CP_ALWAYS_ON_COUNTER);
        } while (High != AdrGpuRead(Adapter, ADR_CP_ALWAYS_ON_COUNTER + 1));
        Query->Timestamp = ((ULONG64)High << 32) | Low;
    }
    ExReleaseFastMutex(&Adapter->Lock);
}

NTSTATUS
NTAPI
AdrDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PADR_ADAPTER Adapter = DeviceObject->DeviceExtension;
    PADR_CLIENT Client = Stack->FileObject ? Stack->FileObject->FsContext : NULL;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG Input = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG Output = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    ULONG Written = 0;
    NTSTATUS Status = STATUS_INVALID_PARAMETER;

    if (!Client)
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
        goto Done;
    }
    switch (Code)
    {
        case IOCTL_QCOM_ADRENO_QUERY:
            if (Output < sizeof(QCOM_ADRENO_QUERY))
                break;
            AdrQuery(Adapter, Client, Buffer);
            Written = sizeof(QCOM_ADRENO_QUERY);
            Status = STATUS_SUCCESS;
            break;

        case IOCTL_QCOM_ADRENO_BO_CREATE:
        case IOCTL_QCOM_ADRENO_BO_IMPORT:
            if (Input < sizeof(QCOM_ADRENO_BO) || Output < sizeof(QCOM_ADRENO_BO))
                break;
            ExAcquireFastMutex(&Client->Lock);
            Status = AdrBufferCreate(Adapter, Client, Buffer, Code == IOCTL_QCOM_ADRENO_BO_IMPORT);
            ExReleaseFastMutex(&Client->Lock);
            Written = sizeof(QCOM_ADRENO_BO);
            break;

        case IOCTL_QCOM_ADRENO_BO_CLOSE:
            if (Input < sizeof(ULONG))
                break;
            ExAcquireFastMutex(&Client->Lock);
            Status = AdrBufferClose(Adapter, Client, *(PULONG)Buffer);
            ExReleaseFastMutex(&Client->Lock);
            break;

        case IOCTL_QCOM_ADRENO_SUBMIT:
            if (Input < sizeof(QCOM_ADRENO_SUBMIT) || Output < FIELD_OFFSET(QCOM_ADRENO_SUBMIT, Command))
                break;
            if (Adapter->Report.State != QcomAdrenoReady)
                Status = STATUS_DEVICE_NOT_READY;
            else
                Status = AdrClientSubmit(Adapter, Client, Buffer, Input);
            Written = FIELD_OFFSET(QCOM_ADRENO_SUBMIT, Command);
            break;

        case IOCTL_QCOM_ADRENO_WAIT:
            if (Input < sizeof(QCOM_ADRENO_WAIT))
                break;
            if (Adapter->Report.State != QcomAdrenoReady)
                Status = STATUS_DEVICE_NOT_READY;
            else
                Status = AdrWait(Adapter, &Client->Queue, ((PQCOM_ADRENO_WAIT)Buffer)->Fence,
                                 ((PQCOM_ADRENO_WAIT)Buffer)->Milliseconds, TRUE);
            break;

        case IOCTL_QCOM_ADRENO_BO_WAIT:
            if (Input < sizeof(QCOM_ADRENO_BO_WAIT))
                break;
            if (Adapter->Report.State != QcomAdrenoReady)
                Status = STATUS_DEVICE_NOT_READY;
            else
                Status = AdrClientWaitShared(Adapter, Client, Buffer);
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

Done:
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = NT_SUCCESS(Status) ? Written : 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

NTSTATUS
NTAPI
AdrCreate(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PADR_ADAPTER Adapter = DeviceObject->DeviceExtension;
    PADR_CLIENT Client;
    NTSTATUS Status = STATUS_INSUFFICIENT_RESOURCES;

    if (!Adapter->Kernel)
    {
        Status = STATUS_DEVICE_NOT_READY;
        goto Done;
    }
    Client = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Client), ADR_TAG);
    if (!Client)
        goto Done;
    ExInitializeFastMutex(&Client->Lock);
    AdrQueueInitialize(&Client->Queue);
    Client->PageBits = ExAllocatePoolZero(PagedPool, ADR_CLIENT_PAGES / 8, ADR_TAG);
    Client->Padding = AdrAllocatePages(PAGE_SIZE, MmCached);
    if (Client->PageBits && Client->Padding)
        Status = AdrSpaceCreate(&Client->Queue.Space);
    if (NT_SUCCESS(Status))
    {
        Status = AdrSpaceMap(&Client->Queue.Space, ADR_KERNEL_BASE + ADR_RING_OFFSET, Adapter->KernelMdl,
                             ADR_RING_OFFSET, ADR_FENCE_OFFSET - ADR_RING_OFFSET, ADR_PTE_READ_ONLY);
    }
    if (NT_SUCCESS(Status))
    {
        Status = AdrSpaceMap(&Client->Queue.Space, ADR_KERNEL_BASE + ADR_FENCE_OFFSET, Adapter->KernelMdl,
                             ADR_FENCE_OFFSET, PAGE_SIZE, ADR_PTE_READ_WRITE);
    }
    if (!NT_SUCCESS(Status))
    {
        AdrSpaceDestroy(&Client->Queue.Space);
        if (Client->Padding)
            AdrFreePages(Client->Padding);
        if (Client->PageBits)
            ExFreePoolWithTag(Client->PageBits, ADR_TAG);
        ExFreePoolWithTag(Client, ADR_TAG);
        goto Done;
    }
    RtlInitializeBitMap(&Client->Pages, Client->PageBits, ADR_CLIENT_PAGES);
    InitializeListHead(&Client->Closed);
    Client->Process = PsGetCurrentProcess();
    ObReferenceObject(Client->Process);
    ExAcquireFastMutex(&Adapter->ImportLock);
    InsertTailList(&Adapter->Clients, &Client->Link);
    ExReleaseFastMutex(&Adapter->ImportLock);
    IoGetCurrentIrpStackLocation(Irp)->FileObject->FsContext = Client;

Done:
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

NTSTATUS
NTAPI
AdrCleanup(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PADR_ADAPTER Adapter = DeviceObject->DeviceExtension;
    PADR_CLIENT Client = IoGetCurrentIrpStackLocation(Irp)->FileObject->FsContext;
    ULONG Index;

    if (Client)
    {
        ExAcquireFastMutex(&Client->Lock);
        AdrQueueClose(Adapter, &Client->Queue);
        for (Index = 0; Index < Client->Capacity; ++Index)
        {
            if (Client->Buffer[Index])
            {
                AdrBufferRetire(Adapter, Client, Client->Buffer[Index]);
                Client->Buffer[Index] = NULL;
            }
        }
        AdrFreeClosedBuffers(Adapter, Client);
        ASSERT(IsListEmpty(&Client->Closed));
        ExReleaseFastMutex(&Client->Lock);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
AdrClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PADR_ADAPTER Adapter = DeviceObject->DeviceExtension;
    PADR_CLIENT Client = FileObject->FsContext;

    if (Client)
    {
        FileObject->FsContext = NULL;
        ExAcquireFastMutex(&Adapter->ImportLock);
        ASSERT(!Client->Allocated);
        RemoveEntryList(&Client->Link);
        ExReleaseFastMutex(&Adapter->ImportLock);
        AdrSpaceDestroy(&Client->Queue.Space);
        AdrFreePages(Client->Padding);
        if (Client->Buffer)
            ExFreePoolWithTag(Client->Buffer, ADR_TAG);
        ExFreePoolWithTag(Client->PageBits, ADR_TAG);
        ObDereferenceObject(Client->Process);
        ExFreePoolWithTag(Client, ADR_TAG);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}
