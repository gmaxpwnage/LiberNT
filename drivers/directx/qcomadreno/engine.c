/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Secure image, command processor, submission and completion
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "adreno.h"
#include <ntstrsafe.h>

#define ADR_ENGINE_FIRMWARE         L"\\SystemRoot\\system32\\drivers\\qcom\\a630_sqe.fw"
#define ADR_SECURE_HEADER           L"\\SystemRoot\\system32\\drivers\\qcom\\a615_zap.mdt"
#define ADR_SECURE_SEGMENT          L"\\SystemRoot\\system32\\drivers\\qcom\\a615_zap.b%02lu"
#define ADR_FIRMWARE_LIMIT          0x100000

/* Peripheral authentication calls of the secure firmware */
#define ADR_PAS_INITIALIZE          0x42000201
#define ADR_PAS_SET_MEMORY          0x42000202
#define ADR_PAS_START               0x42000205
#define ADR_PAS_GRAPHICS            13
#define ADR_PAS_ONE_VALUE           1
#define ADR_PAS_THREE_VALUES        3
#define ADR_PAS_VALUE_AND_BUFFER    0x82
#define ADR_SECURE_INTERRUPTED      1

#define ADR_ELF_MAGIC               0x464c457f
#define ADR_ELF_LOAD                1
#define ADR_ELF_KIND(Flags)         (((Flags) >> 24) & 7)
#define ADR_ELF_KIND_HASH           2

#define ADR_RING_CONTROL            0x0800020c
#define ADR_NOWHERE                 0x1fffffffff000ULL
#define ADR_HANG_TIMEOUT_MS         2000
#define ADR_ALONE_TIMEOUT_MS        10000
#define ADR_CHECK_MS                20
#define ADR_IDLE_MS                 250
/* Shorter than the pause between two blinks of a caret, and many times the few milliseconds of a start */
#define ADR_POWER_DOWN_MS           200
#define ADR_HALT_TIMEOUT_MS         100
#define ADR_RESET_US                100
#define ADR_START_TIMEOUT_MS        500
#define ADR_SUBMIT_FIXED_DWORDS     13
#define ADR_SUBMIT_COMMAND_DWORDS   4
#define ADR_TEST_VALUE              0xcafe0615

/* So the ring always has room for the next job */
C_ASSERT(ADR_ENGINE_JOBS * (ADR_SUBMIT_FIXED_DWORDS + QCOM_ADRENO_MAX_COMMANDS * ADR_SUBMIT_COMMAND_DWORDS) <
         ADR_RING_DWORDS);

typedef struct _ADR_ELF_HEADER
{
    ULONG Magic;
    UCHAR Ident[12];
    USHORT Type;
    USHORT Machine;
    ULONG Version;
    ULONG Entry;
    ULONG ProgramOffset;
    ULONG SectionOffset;
    ULONG Flags;
    USHORT HeaderSize;
    USHORT ProgramSize;
    USHORT ProgramCount;
} ADR_ELF_HEADER;

typedef struct _ADR_ELF_PROGRAM
{
    ULONG Type;
    ULONG Offset;
    ULONG Virtual;
    ULONG Physical;
    ULONG FileSize;
    ULONG MemorySize;
    ULONG Flags;
    ULONG Align;
} ADR_ELF_PROGRAM;

NTSTATUS
AdrReadFile(
    _In_z_ PCWSTR Path,
    _Outptr_ PVOID *Buffer,
    _Out_ PULONG Size)
{
    FILE_STANDARD_INFORMATION Information;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Name;
    HANDLE File;
    PVOID Data;
    NTSTATUS Status;

    PAGED_CODE();
    *Buffer = NULL;
    *Size = 0;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateFile(&File, GENERIC_READ | SYNCHRONIZE, &Attributes, &IoStatus, NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ZwQueryInformationFile(File, &IoStatus, &Information, sizeof(Information), FileStandardInformation);
    if (NT_SUCCESS(Status) &&
        (Information.EndOfFile.QuadPart <= 0 || Information.EndOfFile.QuadPart > ADR_FIRMWARE_LIMIT))
    {
        Status = STATUS_INVALID_IMAGE_FORMAT;
    }
    if (NT_SUCCESS(Status))
    {
        Data = ExAllocatePoolWithTag(PagedPool, Information.EndOfFile.LowPart, ADR_TAG);
        if (Data)
        {
            Status = ZwReadFile(File, NULL, NULL, NULL, &IoStatus, Data, Information.EndOfFile.LowPart, NULL, NULL);
            if (NT_SUCCESS(Status) && IoStatus.Information != Information.EndOfFile.LowPart)
                Status = STATUS_END_OF_FILE;
            if (NT_SUCCESS(Status))
            {
                *Buffer = Data;
                *Size = Information.EndOfFile.LowPart;
            }
            else
            {
                ExFreePoolWithTag(Data, ADR_TAG);
            }
        }
        else
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    ZwClose(File);
    return Status;
}

static
NTSTATUS
AdrSecureCall(
    _In_ ULONG Function,
    _In_ ULONG Shape,
    _In_ ULONG64 First,
    _In_ ULONG64 Second,
    _In_ ULONG64 Third)
{
    register ULONG64 x0 __asm__("x0") = Function;
    register ULONG64 x1 __asm__("x1");
    register ULONG64 x2 __asm__("x2");
    register ULONG64 x3 __asm__("x3");
    register ULONG64 x4 __asm__("x4");
    register ULONG64 x5 __asm__("x5");
    register ULONG64 x6 __asm__("x6") = 0;
    register ULONG64 x7 __asm__("x7");

    /* The secure firmware gives the processor back for interrupts: x6 names the call to resume */
    do
    {
        x1 = Shape;
        x2 = First;
        x3 = Second;
        x4 = Third;
        x5 = 0;
        x7 = 0;
        __asm__ __volatile__(
            "smc #0"
            : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
            :
            : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    } while (x0 == ADR_SECURE_INTERRUPTED);
    if (x0 || x1)
    {
        DPRINT1("qcomadreno: secure call %08lx returned %I64x %I64x\n", Function, x0, x1);
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
AdrPlaceSecureSegments(
    _Inout_ PADR_ADAPTER Adapter,
    _In_reads_bytes_(Size) const VOID *Image,
    _In_ ULONG Size,
    _Out_ PULONG Used)
{
    const ADR_ELF_HEADER *Header = Image;
    const ADR_ELF_PROGRAM *Program;
    PHYSICAL_ADDRESS Address;
    ULONG Index, Lowest = MAXULONG, Length, Offset;
    PUCHAR Target;
    PVOID Segment;
    WCHAR Path[sizeof(ADR_SECURE_SEGMENT) / sizeof(WCHAR)];
    NTSTATUS Status = STATUS_SUCCESS;

    *Used = 0;
    if (Size < sizeof(*Header) || Header->Magic != ADR_ELF_MAGIC || Header->ProgramSize != sizeof(*Program) ||
        Header->ProgramOffset > Size || (Header->ProgramOffset & (sizeof(ULONG) - 1)) ||
        Header->ProgramCount > (Size - Header->ProgramOffset) / sizeof(*Program))
    {
        return STATUS_INVALID_IMAGE_FORMAT;
    }
    Program = (const ADR_ELF_PROGRAM *)((const UCHAR *)Image + Header->ProgramOffset);
#define ADR_IS_LOADED(P) ((P)->Type == ADR_ELF_LOAD && ADR_ELF_KIND((P)->Flags) != ADR_ELF_KIND_HASH && (P)->MemorySize)
    for (Index = 0; Index < Header->ProgramCount; ++Index)
    {
        if (ADR_IS_LOADED(&Program[Index]))
            Lowest = min(Lowest, Program[Index].Physical);
    }
    if (Lowest == MAXULONG)
        return STATUS_INVALID_IMAGE_FORMAT;

    Address.QuadPart = (LONGLONG)Adapter->ZapBase;
    Target = MmMapIoSpace(Address, (SIZE_T)Adapter->ZapSize, MmWriteCombined);
    if (!Target)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Target, (SIZE_T)Adapter->ZapSize);
    for (Index = 0; NT_SUCCESS(Status) && Index < Header->ProgramCount; ++Index)
    {
        if (!ADR_IS_LOADED(&Program[Index]))
            continue;
        Offset = Program[Index].Physical - Lowest;
        if (Offset > Adapter->ZapSize || Program[Index].MemorySize > Adapter->ZapSize - Offset)
        {
            Status = STATUS_INVALID_IMAGE_FORMAT;
            break;
        }
        *Used = max(*Used, Offset + Program[Index].MemorySize);
        if (!Program[Index].FileSize)
            continue;
        RtlStringCbPrintfW(Path, sizeof(Path), ADR_SECURE_SEGMENT, Index);
        Status = AdrReadFile(Path, &Segment, &Length);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("qcomadreno: %ws could not be read: %lx\n", Path, Status);
            break;
        }
        if (Length == Program[Index].FileSize && Length <= Program[Index].MemorySize)
            RtlCopyMemory(Target + Offset, Segment, Length);
        else
            Status = STATUS_INVALID_IMAGE_FORMAT;
        ExFreePoolWithTag(Segment, ADR_TAG);
    }
#undef ADR_IS_LOADED
    __dsb(_ARM64_BARRIER_SY);
    MmUnmapIoSpace(Target, (SIZE_T)Adapter->ZapSize);
    *Used = (ULONG)ROUND_TO_PAGES(*Used);
    return Status;
}

/* The graphics block starts in secure mode and only this signed image can let it out */
NTSTATUS
AdrLoadSecureImage(
    _Inout_ PADR_ADAPTER Adapter)
{
    PHYSICAL_ADDRESS Low, High, Boundary;
    PVOID Image, Metadata = NULL;
    ULONG Size, Used;
    NTSTATUS Status;

    Status = AdrReadFile(ADR_SECURE_HEADER, &Image, &Size);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomadreno: %ws could not be read: %lx\n", ADR_SECURE_HEADER, Status);
        return Status;
    }
    Low.QuadPart = 0;
    High.QuadPart = MAXULONG;
    Boundary.QuadPart = 0;
    Metadata = MmAllocateContiguousMemorySpecifyCache(Size, Low, High, Boundary, MmNonCached);
    if (!Metadata)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }
    RtlCopyMemory(Metadata, Image, Size);
    __dsb(_ARM64_BARRIER_SY);
    Status = AdrSecureCall(ADR_PAS_INITIALIZE, ADR_PAS_VALUE_AND_BUFFER, ADR_PAS_GRAPHICS,
                           (ULONG64)MmGetPhysicalAddress(Metadata).QuadPart, 0);
    if (!NT_SUCCESS(Status))
        goto Done;
    Status = AdrPlaceSecureSegments(Adapter, Image, Size, &Used);
    if (!NT_SUCCESS(Status))
        goto Done;
    Status = AdrSecureCall(ADR_PAS_SET_MEMORY, ADR_PAS_THREE_VALUES, ADR_PAS_GRAPHICS, Adapter->ZapBase, Used);
    if (!NT_SUCCESS(Status))
        goto Done;
    Status = AdrSecureCall(ADR_PAS_START, ADR_PAS_ONE_VALUE, ADR_PAS_GRAPHICS, 0, 0);

Done:
    if (Metadata)
        MmFreeContiguousMemorySpecifyCache(Metadata, Size, MmNonCached);
    ExFreePoolWithTag(Image, ADR_TAG);
    return Status;
}

static
VOID
AdrGpuWrite64(
    _In_ PADR_ADAPTER Adapter,
    _In_ ULONG Register,
    _In_ ULONG64 Value)
{
    AdrGpuWrite(Adapter, Register, (ULONG)Value);
    AdrGpuWrite(Adapter, Register + 1, (ULONG)(Value >> 32));
}

static
VOID
AdrRingEmit(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ ULONG Value)
{
    ((volatile ULONG *)(Adapter->Kernel + ADR_RING_OFFSET))[Adapter->RingWrite] = Value;
    Adapter->RingWrite = (Adapter->RingWrite + 1) % ADR_RING_DWORDS;
}

static
VOID
AdrRingEvent(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ ULONG Event)
{
    AdrRingEmit(Adapter, AdrPacketHeader(ADR_CP_EVENT_WRITE, 1));
    AdrRingEmit(Adapter, Event);
}

/* Ends what was emitted with the next fence and lets the command processor see it */
static
ULONG
AdrRingSubmit(
    _Inout_ PADR_ADAPTER Adapter)
{
    if (AdrFenceReached(Adapter, Adapter->Submitted))
    {
        Adapter->Progress = KeQueryPerformanceCounter(NULL).QuadPart;
        KeSetEvent(&Adapter->WorkEvent, IO_NO_INCREMENT, FALSE);
    }
    AdrRingEmit(Adapter, AdrPacketHeader(ADR_CP_EVENT_WRITE, 4));
    AdrRingEmit(Adapter, ADR_EVENT_CACHE_FLUSH_TS | ADR_EVENT_INTERRUPT);
    AdrRingEmit(Adapter, ADR_KERNEL_BASE + ADR_FENCE_OFFSET);
    AdrRingEmit(Adapter, 0);
    AdrRingEmit(Adapter, ++Adapter->Submitted);
    __dsb(_ARM64_BARRIER_SY);
    AdrGpuWrite(Adapter, ADR_CP_RB_WPTR, Adapter->RingWrite);
    return Adapter->Submitted;
}

static
VOID
AdrReportHang(
    _Inout_ PADR_ADAPTER Adapter)
{
    Adapter->Report.HangFence = *AdrFence(Adapter);
    Adapter->Report.HangCommands = ((ULONG64)AdrGpuRead(Adapter, ADR_CP_IB1_BASE + 1) << 32) |
                                   AdrGpuRead(Adapter, ADR_CP_IB1_BASE);
    Adapter->Report.HangCommandsLeft = AdrGpuRead(Adapter, ADR_CP_IB1_REM_SIZE);
    Adapter->Report.HangProtection = AdrGpuRead(Adapter, ADR_CP_PROTECT_STATUS);
    DPRINT1("qcomadreno: stopped at fence %lx of %lx, ring %lx of %lx, busy %08lx, interrupts %08lx, "
             "CP fault %08lx, CP interrupts %08lx, CP protection %08lx, commands at %08lx%08lx with %lx left\n",
             *AdrFence(Adapter), Adapter->Submitted, AdrGpuRead(Adapter, ADR_CP_RB_RPTR), Adapter->RingWrite,
             AdrGpuRead(Adapter, ADR_RBBM_STATUS), Adapter->Report.HangInterrupts,
             AdrGpuRead(Adapter, ADR_CP_HW_FAULT), AdrGpuRead(Adapter, ADR_CP_INTERRUPT_STATUS),
             AdrGpuRead(Adapter, ADR_CP_PROTECT_STATUS),
             AdrGpuRead(Adapter, ADR_CP_IB1_BASE + 1), AdrGpuRead(Adapter, ADR_CP_IB1_BASE),
             AdrGpuRead(Adapter, ADR_CP_IB1_REM_SIZE));
    AdrBankReportFault(Adapter, ADR_BANK_GRAPHICS);
}

BOOLEAN
NTAPI
AdrInterrupt(
    _In_ PKINTERRUPT Interrupt,
    _In_ PVOID Context)
{
    PADR_ADAPTER Adapter = Context;
    ULONG Status;

    UNREFERENCED_PARAMETER(Interrupt);
    if (Adapter->PoweredDown)
        return FALSE;
    Status = AdrGpuRead(Adapter, ADR_RBBM_INT_0_STATUS);
    if (!(Status & ADR_INT_ENABLED))
        return FALSE;
    if (Status & ADR_INT_FATAL)
    {
        AdrGpuWrite(Adapter, ADR_RBBM_INT_0_MASK, 0);
        Adapter->Report.HangInterrupts = Status;
        InterlockedExchange(&Adapter->Hung, TRUE);
    }
    AdrGpuWrite(Adapter, ADR_RBBM_INT_CLEAR_CMD, Status);
    Adapter->Progress = KeQueryPerformanceCounter(NULL).QuadPart;
    InterlockedIncrement(&Adapter->Interrupts);
    KeInsertQueueDpc(&Adapter->FenceDpc, NULL, NULL);
    return TRUE;
}

VOID
NTAPI
AdrFenceDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    PADR_ADAPTER Adapter = Context;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    KeAcquireSpinLockAtDpcLevel(&Adapter->QueueLock);
    AdrFeedEngine(Adapter);
    KeReleaseSpinLockFromDpcLevel(&Adapter->QueueLock);
    KeSetEvent(&Adapter->FenceEvent, IO_NO_INCREMENT, FALSE);
    if (Adapter->Hung)
    {
        KeSetEvent(&Adapter->WorkEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&Adapter->HangEvent, IO_NO_INCREMENT, FALSE);
    }
}

/* A long computation is fine for as long as nobody else needs the engine */
static
BOOLEAN
AdrIsHung(
    _In_ PADR_ADAPTER Adapter)
{
    LONGLONG Progress = Adapter->Progress, Contended = Adapter->Contended;
    LARGE_INTEGER Now, Frequency;

    if (Adapter->Hung)
        return TRUE;
    if (AdrFenceReached(Adapter, Adapter->Submitted))
        return FALSE;
    if (Adapter->AbandonedQueue && Adapter->AbandonedQueue == Adapter->ActiveQueue)
        return TRUE;
    Now = KeQueryPerformanceCounter(&Frequency);
    if (Contended && Now.QuadPart - max(Progress, Contended) > Frequency.QuadPart * ADR_HANG_TIMEOUT_MS / 1000)
        return TRUE;
    return Now.QuadPart - Progress > Frequency.QuadPart * ADR_ALONE_TIMEOUT_MS / 1000;
}

static
NTSTATUS
AdrWaitFence(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ ULONG Fence,
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Slice, Now, Frequency, End;

    if (AdrFenceReached(Adapter, Fence))
        return STATUS_SUCCESS;
    End = KeQueryPerformanceCounter(&Frequency);
    End.QuadPart += Frequency.QuadPart * Milliseconds / 1000;
    /* The event is shared, so another waiter may clear it first: a short wait bounds that */
    Slice.QuadPart = -10000LL * 2;
    for (;;)
    {
        KeClearEvent(&Adapter->FenceEvent);
        if (AdrFenceReached(Adapter, Fence))
        {
            KeSetEvent(&Adapter->FenceEvent, IO_NO_INCREMENT, FALSE);
            return STATUS_SUCCESS;
        }
        if (Adapter->Failed || AdrIsHung(Adapter))
            return STATUS_DEVICE_HARDWARE_ERROR;
        Now = KeQueryPerformanceCounter(NULL);
        if (Now.QuadPart >= End.QuadPart)
            return STATUS_IO_TIMEOUT;
        KeWaitForSingleObject(&Adapter->FenceEvent, Executive, KernelMode, FALSE, &Slice);
    }
}

/* Sets up the graphics block as it comes out of a reset and starts the command processor */
static
NTSTATUS
AdrRunEngine(
    _Inout_ PADR_ADAPTER Adapter)
{
    static const ULONG WideAddresses[] =
    {
        ADR_CP_ADDR_MODE_CNTL, ADR_VSC_ADDR_MODE_CNTL, ADR_GRAS_ADDR_MODE_CNTL, ADR_RB_ADDR_MODE_CNTL,
        ADR_PC_ADDR_MODE_CNTL, ADR_HLSQ_ADDR_MODE_CNTL, ADR_VFD_ADDR_MODE_CNTL, ADR_VPC_ADDR_MODE_CNTL,
        ADR_UCHE_ADDR_MODE_CNTL, ADR_SP_ADDR_MODE_CNTL, ADR_TPL1_ADDR_MODE_CNTL,
        ADR_RBBM_SECVID_TSB_ADDR_MODE_CNTL
    };
    static const ULONG Initialize[] = { 0x2f, 3, 0x20000000, 0, 0, 0, 0, 0 };
    volatile ULONG *Test = AdrFence(Adapter) + 1;
    ULONG Index;
    NTSTATUS Status;

    AdrBankStart(Adapter, ADR_BANK_GRAPHICS, 0, &Adapter->GraphicsSpace);
    Adapter->RingWrite = 0;
    *Test = 0;

    AdrGpuWrite(Adapter, ADR_GBIF_HALT, 0);
    AdrGpuWrite(Adapter, ADR_RBBM_GBIF_HALT, 0);
    AdrGpuWrite(Adapter, ADR_RBBM_SECVID_TSB_CNTL, 0);
    AdrGpuWrite64(Adapter, ADR_RBBM_SECVID_TSB_TRUSTED_BASE, 0);
    AdrGpuWrite(Adapter, ADR_RBBM_SECVID_TSB_TRUSTED_SIZE, 0);
    for (Index = 0; Index < RTL_NUMBER_OF(WideAddresses); ++Index)
        AdrGpuWrite(Adapter, WideAddresses[Index], 1);
    AdrGpuWrite(Adapter, ADR_RBBM_VBIF_CLIENT_QOS_CNTL, 3);
    AdrGpuWrite(Adapter, ADR_RBBM_PERFCTR_GPU_BUSY_MASKED, MAXULONG);
    AdrGpuWrite64(Adapter, ADR_UCHE_WRITE_RANGE_MAX, ADR_NOWHERE + 0xfc0);
    AdrGpuWrite64(Adapter, ADR_UCHE_TRAP_BASE, ADR_NOWHERE);
    AdrGpuWrite64(Adapter, ADR_UCHE_WRITE_THRU_BASE, ADR_NOWHERE);
    AdrGpuWrite64(Adapter, ADR_UCHE_GMEM_RANGE_MIN, ADR_GMEM_BASE);
    AdrGpuWrite64(Adapter, ADR_UCHE_GMEM_RANGE_MAX, ADR_GMEM_BASE + ADR_GMEM_SIZE - 1);
    AdrGpuWrite(Adapter, ADR_UCHE_FILTER_CNTL, 0x804);
    AdrGpuWrite(Adapter, ADR_UCHE_CACHE_WAYS, 4);
    AdrGpuWrite(Adapter, ADR_CP_ROQ_THRESHOLDS_2, 0x010000c0);
    AdrGpuWrite(Adapter, ADR_CP_ROQ_THRESHOLDS_1, 0x8040362c);
    AdrGpuWrite(Adapter, ADR_CP_MEM_POOL_SIZE, 128);
    AdrGpuWrite(Adapter, ADR_PC_DBG_ECO_CNTL, 0x18000);
    AdrGpuWrite(Adapter, ADR_CP_AHB_CNTL, 1);
    AdrGpuWrite(Adapter, ADR_RBBM_PERFCTR_CNTL, 1);
    AdrGpuWrite(Adapter, ADR_RBBM_INTERFACE_HANG_INT_CNTL, 0x401fffff);
    AdrGpuWrite(Adapter, ADR_UCHE_CLIENT_PF, 0x81);
    AdrGpuWrite(Adapter, ADR_RB_NC_MODE_CNTL, ADR_SURFACE_LOWER_BIT << 1);
    AdrGpuWrite(Adapter, ADR_TPL1_NC_MODE_CNTL, ADR_SURFACE_LOWER_BIT << 1);
    AdrGpuWrite(Adapter, ADR_SP_NC_MODE_CNTL, ADR_SURFACE_LOWER_BIT << 1);
    AdrGpuWrite(Adapter, ADR_UCHE_MODE_CNTL, ADR_SURFACE_LOWER_BIT << 21);
    /* TODO: program clock gating */
    AdrProtectRegisters(Adapter);
    AdrGpuWrite64(Adapter, ADR_CP_SQE_INSTR_BASE, ADR_KERNEL_BASE + ADR_SQE_OFFSET);
    AdrGpuWrite64(Adapter, ADR_CP_RB_BASE, ADR_KERNEL_BASE + ADR_RING_OFFSET);
    AdrGpuWrite(Adapter, ADR_CP_RB_CNTL, ADR_RING_CONTROL);
    AdrGpuWrite(Adapter, ADR_RBBM_INT_CLEAR_CMD, MAXULONG);
    AdrGpuWrite(Adapter, ADR_RBBM_INT_0_MASK, ADR_INT_ENABLED);
    __dsb(_ARM64_BARRIER_SY);
    AdrGpuWrite(Adapter, ADR_CP_SQE_CNTL, 1);

    AdrRingEmit(Adapter, AdrPacketHeader(ADR_CP_ME_INIT, RTL_NUMBER_OF(Initialize)));
    for (Index = 0; Index < RTL_NUMBER_OF(Initialize); ++Index)
        AdrRingEmit(Adapter, Initialize[Index]);
    AdrRingEmit(Adapter, AdrPacketHeader(ADR_CP_SET_SECURE_MODE, 1));
    AdrRingEmit(Adapter, 0);
    AdrRingEmit(Adapter, AdrPacketHeader(ADR_CP_MEM_WRITE, 3));
    AdrRingEmit(Adapter, ADR_KERNEL_BASE + ADR_FENCE_OFFSET + sizeof(ULONG));
    AdrRingEmit(Adapter, 0);
    AdrRingEmit(Adapter, ADR_TEST_VALUE);
    Status = AdrWaitFence(Adapter, AdrRingSubmit(Adapter), ADR_START_TIMEOUT_MS);
    if (NT_SUCCESS(Status) && *Test != ADR_TEST_VALUE)
        Status = STATUS_DEVICE_DATA_ERROR;
    if (!NT_SUCCESS(Status))
        AdrReportHang(Adapter);
    return Status;
}

static
NTSTATUS
AdrHaltBus(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ ULONG Request,
    _In_ ULONG Acknowledge,
    _In_ ULONG Bit)
{
    ULONG Waited;

    AdrGpuWrite(Adapter, Request, Bit);
    for (Waited = 0; Waited < ADR_HALT_TIMEOUT_MS; ++Waited)
    {
        if (AdrGpuRead(Adapter, Acknowledge) & Bit)
            return STATUS_SUCCESS;
        AdrSleep(1);
    }
    DPRINT1("qcomadreno: memory accesses did not stop, register %05lx reads %08lx\n", Acknowledge,
             AdrGpuRead(Adapter, Acknowledge));
    return STATUS_IO_TIMEOUT;
}

static
NTSTATUS
AdrHaltEngine(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    AdrGpuWrite(Adapter, ADR_RBBM_INT_0_MASK, 0);
    AdrGpuWrite(Adapter, ADR_CP_SQE_CNTL, 3);
    /* Losing a memory access half way could block the bus for the whole system */
    Status = AdrHaltBus(Adapter, ADR_RBBM_GBIF_HALT, ADR_RBBM_GBIF_HALT_ACK, 1);
    if (NT_SUCCESS(Status))
        Status = AdrHaltBus(Adapter, ADR_GBIF_HALT, ADR_GBIF_HALT_ACK, 1);
    if (NT_SUCCESS(Status))
        Status = AdrHaltBus(Adapter, ADR_GBIF_HALT, ADR_GBIF_HALT_ACK, 2);
    return Status;
}

static
NTSTATUS
AdrResetEngine(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    Status = AdrHaltEngine(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    AdrGpuWrite(Adapter, ADR_RBBM_SW_RESET_CMD, 1);
    AdrGpuRead(Adapter, ADR_RBBM_SW_RESET_CMD);
    KeStallExecutionProcessor(ADR_RESET_US);
    AdrGpuWrite(Adapter, ADR_RBBM_SW_RESET_CMD, 0);
    AdrGpuRead(Adapter, ADR_RBBM_SW_RESET_CMD);
    KeStallExecutionProcessor(ADR_RESET_US);
    return AdrShadersOn(Adapter);
}

/* Only the client that stopped the engine loses work, because the queues take turns when nothing is under way */
static
VOID
AdrRecover(
    _Inout_ PADR_ADAPTER Adapter)
{
    PADR_QUEUE Queue;
    NTSTATUS Status;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    Queue = Adapter->ActiveQueue;
    Adapter->Paused = !Adapter->Failed && AdrIsHung(Adapter);
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    if (!Adapter->Paused)
        return;
    if (Adapter->Hung || !Queue || Queue != Adapter->AbandonedQueue)
        AdrReportHang(Adapter);
    ++Adapter->Report.Restarts;
    Status = AdrResetEngine(Adapter);
    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    if (NT_SUCCESS(Status))
    {
        *AdrFence(Adapter) = Adapter->Submitted;
        InterlockedExchange(&Adapter->Hung, FALSE);
    }
    if (Queue)
        ++Queue->Restarts;
    AdrQueueAdvance(Adapter);
    AdrQueueActivate(Adapter, NULL);
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    if (NT_SUCCESS(Status))
        Status = AdrRunEngine(Adapter);
    if (!NT_SUCCESS(Status))
        InterlockedExchange(&Adapter->Failed, TRUE);
    DPRINT1("qcomadreno: restart finished with %lx\n", Status);
    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    Adapter->Paused = FALSE;
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
}

static
VOID
AdrSetPoweredDown(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ BOOLEAN PoweredDown)
{
    KIRQL Irql;

    Irql = KeAcquireInterruptSpinLock(Adapter->Interrupt);
    Adapter->PoweredDown = PoweredDown;
    KeReleaseInterruptSpinLock(Adapter->Interrupt, Irql);
}

/* Lock is held, and the queues are paused */
static
VOID
AdrSwitchOn(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;
    KIRQL Irql;

    Status = AdrPowerUp(Adapter);
    if (NT_SUCCESS(Status))
    {
        AdrSetPoweredDown(Adapter, FALSE);
        Status = AdrRunEngine(Adapter);
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomadreno: switching on failed with %lx, trying once more from the start\n", Status);
        Adapter->StaysOn = TRUE;
        AdrSetPoweredDown(Adapter, TRUE);
        *AdrFence(Adapter) = Adapter->Submitted;
        InterlockedExchange(&Adapter->Hung, FALSE);
        Status = AdrPowerCycle(Adapter);
        if (NT_SUCCESS(Status))
        {
            AdrSetPoweredDown(Adapter, FALSE);
            Status = AdrRunEngine(Adapter);
        }
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomadreno: the graphics block did not come back: %lx\n", Status);
        InterlockedExchange(&Adapter->Failed, TRUE);
    }
    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    Adapter->Paused = FALSE;
    AdrFeedEngine(Adapter);
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
}

/* Switches the graphics block off if there is nothing to do */
static
VOID
AdrSwitchOff(
    _Inout_ PADR_ADAPTER Adapter)
{
    PADR_QUEUE Queue;
    NTSTATUS Status;
    KIRQL Irql;

    ExAcquireFastMutex(&Adapter->Lock);
    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    AdrFeedEngine(Adapter);
    Queue = Adapter->ActiveQueue;
    Adapter->Paused = !Adapter->Hung && !Adapter->Failed && IsListEmpty(&Adapter->Waiting) &&
                      (!Queue || (IsListEmpty(&Queue->Jobs) && Queue->Finished == Queue->Started)) &&
                      AdrFenceReached(Adapter, Adapter->Submitted);
    if (Adapter->Paused && Queue)
        AdrQueueActivate(Adapter, NULL);
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    if (Adapter->Paused)
    {
        Status = AdrHaltEngine(Adapter);
        /* The management processor uses the same bus and gets stuck without it */
        AdrGpuWrite(Adapter, ADR_GBIF_HALT, 0);
        AdrSetPoweredDown(Adapter, TRUE);
        if (NT_SUCCESS(Status))
            Status = AdrPowerDown(Adapter);
        if (NT_SUCCESS(Status))
        {
            ++Adapter->Report.Sleeps;
        }
        else
        {
            DPRINT1("qcomadreno: the graphics block stays on: %lx\n", Status);
            Adapter->StaysOn = TRUE;
            AdrSwitchOn(Adapter);
        }
    }
    ExReleaseFastMutex(&Adapter->Lock);
}

/* Nobody else restarts the engine, so a hang ends without a client that waits for it */
VOID
AdrWatchEngine(
    _Inout_ PADR_ADAPTER Adapter)
{
    LARGE_INTEGER Period, Idle, PowerDown;
    PLARGE_INTEGER Timeout;
    BOOLEAN Busy;
    KIRQL Irql;
    NTSTATUS Status;

    Period.QuadPart = -10000LL * ADR_CHECK_MS;
    Idle.QuadPart = -10000LL * ADR_IDLE_MS;
    PowerDown.QuadPart = -10000LL * ADR_POWER_DOWN_MS;
    while (!Adapter->Stopping)
    {
        if (Adapter->Level > 1 && !Adapter->PoweredDown)
            Timeout = &Idle;
        else
            Timeout = Adapter->PoweredDown || Adapter->StaysOn || Adapter->Failed ? NULL : &PowerDown;
        Status = KeWaitForSingleObject(&Adapter->WorkEvent, Executive, KernelMode, FALSE, Timeout);
        if (Adapter->Stopping)
            break;
        if (Status == STATUS_TIMEOUT && Timeout == &PowerDown)
        {
            AdrSwitchOff(Adapter);
            continue;
        }
        if (Adapter->PoweredDown)
        {
            if (Adapter->Failed || IsListEmpty(&Adapter->Waiting))
                continue;
            ExAcquireFastMutex(&Adapter->Lock);
            AdrSwitchOn(Adapter);
            ExReleaseFastMutex(&Adapter->Lock);
        }
        do
        {
            KeWaitForSingleObject(&Adapter->HangEvent, Executive, KernelMode, FALSE, &Period);
            if (AdrIsHung(Adapter))
            {
                ExAcquireFastMutex(&Adapter->Lock);
                AdrRecover(Adapter);
                ExReleaseFastMutex(&Adapter->Lock);
            }
            KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
            AdrFeedEngine(Adapter);
            Busy = Adapter->Hung ||
                   (Adapter->ActiveQueue && Adapter->ActiveQueue->Finished != Adapter->ActiveQueue->Started);
            KeReleaseSpinLock(&Adapter->QueueLock, Irql);
            if (!Adapter->Failed)
                AdrFollowLoad(Adapter);
        } while (Busy && !Adapter->Stopping && !Adapter->Failed);
    }
}

ULONG
AdrRingRun(
    _Inout_ PADR_ADAPTER Adapter,
    _In_reads_(Count) const QCOM_ADRENO_COMMAND *Command,
    _In_ ULONG Count)
{
    ULONG Index;

    AdrRingEvent(Adapter, ADR_EVENT_CCU_CLEAN_DEPTH);
    AdrRingEvent(Adapter, ADR_EVENT_CCU_CLEAN_COLOR);
    AdrRingEvent(Adapter, ADR_EVENT_CACHE_INVALIDATE);
    AdrRingEmit(Adapter, AdrPacketHeader(ADR_CP_WAIT_FOR_IDLE, 0));
    for (Index = 0; Index < Count; ++Index)
    {
        AdrRingEmit(Adapter, AdrPacketHeader(ADR_CP_INDIRECT_BUFFER, 3));
        AdrRingEmit(Adapter, (ULONG)Command[Index].GpuAddress);
        AdrRingEmit(Adapter, (ULONG)(Command[Index].GpuAddress >> 32));
        AdrRingEmit(Adapter, Command[Index].Dwords);
    }
    return AdrRingSubmit(Adapter);
}

static
NTSTATUS
AdrLoadEngine(
    _Inout_ PADR_ADAPTER Adapter)
{
    PULONG Code;
    ULONG Size;
    NTSTATUS Status;

    Status = AdrReadFile(ADR_ENGINE_FIRMWARE, (PVOID *)&Code, &Size);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomadreno: %ws could not be read: %lx\n", ADR_ENGINE_FIRMWARE, Status);
        return Status;
    }
    /* The first word is the length of the file, not code */
    if (Size <= sizeof(ULONG) || Size - sizeof(ULONG) > ADR_SQE_LIMIT)
        Status = STATUS_INVALID_IMAGE_FORMAT;
    else
        RtlCopyMemory(Adapter->Kernel + ADR_SQE_OFFSET, Code + 1, Size - sizeof(ULONG));
    ExFreePoolWithTag(Code, ADR_TAG);
    return Status;
}

/* Whether graphics accesses go through the processor's caches depends on the wiring: both ends of this copy stay there */
static
BOOLEAN
AdrTestCoherence(
    _Inout_ PADR_ADAPTER Adapter)
{
    static const ULONG Address = ADR_KERNEL_BASE + ADR_KERNEL_SIZE, Count = PAGE_SIZE / 2 / sizeof(ULONG);
    volatile ULONG *Memory;
    ULONG Index = 0;
    PMDL Mdl;

    Mdl = AdrAllocatePages(PAGE_SIZE, MmCached);
    if (!Mdl)
        return FALSE;
    Memory = MmMapLockedPagesSpecifyCache(Mdl, KernelMode, MmCached, NULL, FALSE,
                                          NormalPagePriority | MdlMappingNoExecute);
    if (Memory && NT_SUCCESS(AdrSpaceMap(&Adapter->GraphicsSpace, Address, Mdl, 0, PAGE_SIZE,
                                         ADR_PTE_READ_WRITE | ADR_PTE_COHERENT)))
    {
        for (Index = 0; Index < Count; ++Index)
        {
            Memory[Index] = ADR_TEST_VALUE + Index;
            Memory[Count + Index] = 0;
        }
        AdrRingEmit(Adapter, AdrPacketHeader(ADR_CP_MEMCPY, 5));
        AdrRingEmit(Adapter, Count);
        AdrRingEmit(Adapter, Address);
        AdrRingEmit(Adapter, 0);
        AdrRingEmit(Adapter, Address + Count * sizeof(ULONG));
        AdrRingEmit(Adapter, 0);
        AdrRingEmit(Adapter, AdrPacketHeader(ADR_CP_WAIT_MEM_WRITES, 0));
        Index = 0;
        if (NT_SUCCESS(AdrWaitFence(Adapter, AdrRingSubmit(Adapter), ADR_START_TIMEOUT_MS)))
        {
            while (Index < Count && Memory[Count + Index] == ADR_TEST_VALUE + Index)
                ++Index;
        }
        AdrSpaceUnmap(&Adapter->GraphicsSpace, Address, PAGE_SIZE);
        AdrBankFlush(Adapter, ADR_BANK_GRAPHICS);
    }
    if (Memory)
        MmUnmapLockedPages((PVOID)Memory, Mdl);
    AdrFreePages(Mdl);
    return Index == Count;
}

NTSTATUS
AdrStartEngine(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    Status = AdrLoadEngine(Adapter);
    if (NT_SUCCESS(Status))
        Status = AdrRunEngine(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    Adapter->Coherent = AdrTestCoherence(Adapter);
    DPRINT1("qcomadreno: the command processor runs, caches are %sshared\n", Adapter->Coherent ? "" : "not ");
    return STATUS_SUCCESS;
}
