/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver state and registers
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <ntifs.h>
#include <libernt/drivers/fdtdrv.h>
#include <libernt/drivers/qcomadreno.h>
#include "layout.h"
#define NDEBUG
#include <debug.h>

#define ADR_TAG                     'rdAQ'
#define ADR_CHIP_ID                 0x06010501
#define ADR_GMEM_BASE               0x100000
#define ADR_GMEM_SIZE               0x80000

/* Graphics registers, in dwords from the start of the graphics block */
#define ADR_RBBM_VBIF_CLIENT_QOS_CNTL       0x0010
#define ADR_RBBM_GBIF_HALT                  0x0016
#define ADR_RBBM_GBIF_HALT_ACK              0x0017
#define ADR_RBBM_INTERFACE_HANG_INT_CNTL    0x001f
#define ADR_RBBM_INT_CLEAR_CMD              0x0037
#define ADR_RBBM_INT_0_MASK                 0x0038
#define ADR_RBBM_SW_RESET_CMD               0x0043
#define ADR_RBBM_INT_0_STATUS               0x0201
#define ADR_RBBM_STATUS                     0x0210
#define ADR_RBBM_PERFCTR_CNTL               0x0500
#define ADR_RBBM_PERFCTR_GPU_BUSY_MASKED    0x050b
#define ADR_CP_RB_BASE                      0x0800
#define ADR_CP_RB_CNTL                      0x0802
#define ADR_CP_RB_RPTR                      0x0806
#define ADR_CP_RB_WPTR                      0x0807
#define ADR_CP_SQE_CNTL                     0x0808
#define ADR_CP_HW_FAULT                     0x0821
#define ADR_CP_INTERRUPT_STATUS             0x0823
#define ADR_CP_PROTECT_STATUS               0x0824
#define ADR_CP_SQE_INSTR_BASE               0x0830
#define ADR_CP_ADDR_MODE_CNTL               0x0842
#define ADR_CP_PROTECT_CNTL                 0x084f
#define ADR_CP_PROTECT                      0x0850
#define ADR_CP_ROQ_THRESHOLDS_1             0x08c1
#define ADR_CP_ROQ_THRESHOLDS_2             0x08c2
#define ADR_CP_MEM_POOL_SIZE                0x08c3
#define ADR_CP_IB1_BASE                     0x0928
#define ADR_CP_IB1_REM_SIZE                 0x092a
#define ADR_CP_ALWAYS_ON_COUNTER            0x0980
#define ADR_CP_AHB_CNTL                     0x098d
#define ADR_VSC_ADDR_MODE_CNTL              0x0c01
#define ADR_UCHE_ADDR_MODE_CNTL             0x0e00
#define ADR_UCHE_MODE_CNTL                  0x0e01
#define ADR_UCHE_WRITE_RANGE_MAX            0x0e05
#define ADR_UCHE_WRITE_THRU_BASE            0x0e07
#define ADR_UCHE_TRAP_BASE                  0x0e09
#define ADR_UCHE_GMEM_RANGE_MIN             0x0e0b
#define ADR_UCHE_GMEM_RANGE_MAX             0x0e0d
#define ADR_UCHE_CACHE_WAYS                 0x0e17
#define ADR_UCHE_FILTER_CNTL                0x0e18
#define ADR_UCHE_CLIENT_PF                  0x0e19
#define ADR_GBIF_HALT                       0x3c45
#define ADR_GBIF_HALT_ACK                   0x3c46
#define ADR_GRAS_ADDR_MODE_CNTL             0x8601
#define ADR_RB_ADDR_MODE_CNTL               0x8e05
#define ADR_RB_NC_MODE_CNTL                 0x8e08
#define ADR_VPC_ADDR_MODE_CNTL              0x9601
#define ADR_PC_DBG_ECO_CNTL                 0x9e00
#define ADR_PC_ADDR_MODE_CNTL               0x9e01
#define ADR_VFD_ADDR_MODE_CNTL              0xa601
#define ADR_SP_ADDR_MODE_CNTL               0xae01
#define ADR_SP_NC_MODE_CNTL                 0xae02
#define ADR_TPL1_ADDR_MODE_CNTL             0xb601
#define ADR_TPL1_NC_MODE_CNTL               0xb604
#define ADR_HLSQ_ADDR_MODE_CNTL             0xbe05
#define ADR_RBBM_SECVID_TSB_TRUSTED_BASE    0xf800
#define ADR_RBBM_SECVID_TSB_TRUSTED_SIZE    0xf802
#define ADR_RBBM_SECVID_TSB_CNTL            0xf803
#define ADR_RBBM_SECVID_TSB_ADDR_MODE_CNTL  0xf810

#define ADR_PROTECT_SLOTS                   32

/* Compressed surfaces follow the memory's highest bank bit, 14 on this chip, counted from 13 */
#define ADR_SURFACE_LOWER_BIT               1

#define ADR_INT_CP_HW_ERROR                 (1UL << 9)
#define ADR_INT_CP_CACHE_FLUSH_TS           (1UL << 20)
#define ADR_INT_RBBM_HANG_DETECT            (1UL << 23)
#define ADR_INT_UCHE_OOB_ACCESS             (1UL << 24)
#define ADR_INT_UCHE_TRAP                   (1UL << 25)
#define ADR_INT_FATAL                       (ADR_INT_CP_HW_ERROR | ADR_INT_RBBM_HANG_DETECT | \
                                             ADR_INT_UCHE_OOB_ACCESS | ADR_INT_UCHE_TRAP)
#define ADR_INT_ENABLED                     (ADR_INT_CP_CACHE_FLUSH_TS | ADR_INT_FATAL)

/* Address translation unit: one context bank for the graphics block and one for its manager */
#define ADR_BANK_GRAPHICS                   0
#define ADR_BANK_MANAGEMENT                 1

typedef struct _ADR_WINDOW
{
    PUCHAR Base;
    ULONG Size;
} ADR_WINDOW, *PADR_WINDOW;

typedef struct _ADR_TABLE
{
    LIST_ENTRY Link;
    PULONG64 Entries;
    ULONG64 Physical;
    struct _ADR_TABLE *Child[ADR_TABLE_ENTRIES];
} ADR_TABLE, *PADR_TABLE;

typedef struct _ADR_SPACE
{
    LIST_ENTRY Tables;
    PADR_TABLE Root;
} ADR_SPACE, *PADR_SPACE;

/* Shared memory goes by the number of its first page, which all its users have in common */
typedef struct _ADR_JOB
{
    LIST_ENTRY Link;
    LIST_ENTRY SharedLink;
    struct _ADR_QUEUE *Queue;
    PPFN_NUMBER Shared;
    ULONG SharedCount;
    ULONG Count;
    QCOM_ADRENO_COMMAND Command[ANYSIZE_ARRAY];
} ADR_JOB, *PADR_JOB;

typedef struct _ADR_WAITER
{
    LIST_ENTRY Link;
    KEVENT Event;
    ULONG Fence;
} ADR_WAITER, *PADR_WAITER;

/* One runs and the next is ready, so that other clients do not wait long for their turn */
#define ADR_ENGINE_JOBS                     2

/* The work of one client in its order. Fences count the client's submissions: up to Finished they are done, up to
 * Started the engine has them, each with a fence of its own, in Running, and the rest are in Jobs */
typedef struct _ADR_QUEUE
{
    LIST_ENTRY Link;
    LIST_ENTRY Jobs;
    LIST_ENTRY Waiters;
    ADR_SPACE Space;
    volatile ULONG Finished;
    volatile ULONG Started;
    volatile ULONG Submitted;
    ULONG EngineFence[ADR_ENGINE_JOBS];
    PADR_JOB Running[ADR_ENGINE_JOBS];
    ULONG Restarts;
    BOOLEAN Closed;
} ADR_QUEUE, *PADR_QUEUE;

typedef struct _ADR_ADAPTER
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Lower;
    PDEVICE_OBJECT Pdo;
    CM_PARTIAL_RESOURCE_DESCRIPTOR InterruptResource;
    PKINTERRUPT Interrupt;
    PKTHREAD StartThread;
    KEVENT FenceEvent;
    KDPC FenceDpc;
    KEVENT WorkEvent;
    KEVENT HangEvent;
    volatile BOOLEAN Stopping;
    FAST_MUTEX Lock;

    /* ImportLock covers the lists of clients and of imported buffers, and what the addresses of these lead to. It is
     * taken before Lock */
    FAST_MUTEX ImportLock;
    LIST_ENTRY Clients;
    LIST_ENTRY Imports;
    PCALLBACK_OBJECT UnmapCallback;
    PVOID UnmapRegistration;
    PCALLBACK_OBJECT MemoryCallback;
    PVOID MemoryRegistration;

    ADR_WINDOW Gpu;
    ADR_WINDOW Gmu;
    ADR_WINDOW Smmu;
    ADR_WINDOW ClockController;
    ADR_WINDOW GlobalClocks;
    ADR_WINDOW PowerController;
    ADR_WINDOW PowerSequence;
    ULONG64 GpuBase;
    ULONG64 GmuBase;
    ULONG64 ZapBase;
    ULONG64 ZapSize;

    PMDL KernelMdl;
    PUCHAR Kernel;
    ADR_SPACE ManagementSpace;
    ADR_SPACE GraphicsSpace;

    /* QueueLock covers the queues, the ring and the translation bank of the graphics block. Except during a restart:
     * then the queues are paused, and Lock covers the rest */
    KSPIN_LOCK QueueLock;
    LIST_ENTRY Waiting;
    LIST_ENTRY SharedJobs;
    PADR_QUEUE ActiveQueue;
    PADR_QUEUE volatile AbandonedQueue;
    LONGLONG TurnStart;
    volatile LONGLONG Contended;
    LONGLONG WorkTime;
    LONGLONG MeasureTime;
    BOOLEAN Working;
    BOOLEAN Paused;

    /* No access to the registers of the graphics block then. Changes under Lock, with the interrupt's lock held */
    volatile BOOLEAN PoweredDown;

    /* Of the thread that watches the engine */
    BOOLEAN StaysOn;
    ULONG Level;
    LONGLONG SliceStart;
    LONGLONG SliceWork;
    LONGLONG WindowStart;
    LONGLONG WindowWork;

    BOOLEAN Coherent;
    volatile LONG Hung;
    volatile LONG Failed;
    volatile LONG Interrupts;
    volatile LONGLONG Progress;
    ULONG RingWrite;
    ULONG Submitted;
    QCOM_ADRENO_QUERY Report;
} ADR_ADAPTER, *PADR_ADAPTER;

/* manager.c */
NTSTATUS AdrPowerOn(_Inout_ PADR_ADAPTER Adapter);
NTSTATUS AdrStartManager(_Inout_ PADR_ADAPTER Adapter);
NTSTATUS AdrSetLevel(_Inout_ PADR_ADAPTER Adapter, _In_ ULONG Level);
NTSTATUS AdrKeepAwake(_Inout_ PADR_ADAPTER Adapter);
NTSTATUS AdrShadersOn(_Inout_ PADR_ADAPTER Adapter);
NTSTATUS AdrPowerDown(_Inout_ PADR_ADAPTER Adapter);
NTSTATUS AdrPowerUp(_Inout_ PADR_ADAPTER Adapter);
NTSTATUS AdrPowerCycle(_Inout_ PADR_ADAPTER Adapter);
ULONG64 AdrReadTime(_In_ PADR_ADAPTER Adapter);

/* memory.c */
NTSTATUS AdrSpaceCreate(_Out_ PADR_SPACE Space);
VOID AdrSpaceDestroy(_Inout_ PADR_SPACE Space);
NTSTATUS AdrSpaceMap(_Inout_ PADR_SPACE Space, _In_ ULONG Address, _In_ PMDL Mdl, _In_ ULONG Offset,
                     _In_ ULONG Length, _In_ ULONG64 Access);
NTSTATUS AdrSpaceReserve(_Inout_ PADR_SPACE Space, _In_ ULONG Address, _In_ ULONG Length);
VOID AdrSpaceUnmap(_Inout_ PADR_SPACE Space, _In_ ULONG Address, _In_ ULONG Length);
PMDL AdrAllocatePages(_In_ SIZE_T Size, _In_ MEMORY_CACHING_TYPE Caching);
VOID AdrFreePages(_In_ PMDL Mdl);
VOID AdrBankStart(_Inout_ PADR_ADAPTER Adapter, _In_ ULONG Bank, _In_ ULONG Stream, _In_ PADR_SPACE Space);
VOID AdrBankSwitch(_Inout_ PADR_ADAPTER Adapter, _In_ ULONG Bank, _In_ PADR_SPACE Space);
VOID AdrBankFlush(_Inout_ PADR_ADAPTER Adapter, _In_ ULONG Bank);
ULONG AdrBankReportFault(_Inout_ PADR_ADAPTER Adapter, _In_ ULONG Bank);

/* engine.c */
NTSTATUS AdrReadFile(_In_z_ PCWSTR Path, _Outptr_ PVOID *Buffer, _Out_ PULONG Size);
NTSTATUS AdrLoadSecureImage(_Inout_ PADR_ADAPTER Adapter);
NTSTATUS AdrStartEngine(_Inout_ PADR_ADAPTER Adapter);
ULONG AdrRingRun(_Inout_ PADR_ADAPTER Adapter, _In_reads_(Count) const QCOM_ADRENO_COMMAND *Command, _In_ ULONG Count);
VOID AdrWatchEngine(_Inout_ PADR_ADAPTER Adapter);
KSERVICE_ROUTINE AdrInterrupt;
KDEFERRED_ROUTINE AdrFenceDpc;

/* clock.c */
VOID AdrFollowLoad(_Inout_ PADR_ADAPTER Adapter);

/* queue.c */
VOID AdrQueueInitialize(_Out_ PADR_QUEUE Queue);
VOID AdrMeasure(_Inout_ PADR_ADAPTER Adapter);
VOID AdrQueueAdvance(_Inout_ PADR_ADAPTER Adapter);
VOID AdrQueueActivate(_Inout_ PADR_ADAPTER Adapter, _In_opt_ PADR_QUEUE Queue);
VOID AdrFeedEngine(_Inout_ PADR_ADAPTER Adapter);
NTSTATUS AdrQueueSubmit(_Inout_ PADR_ADAPTER Adapter, _Inout_ PADR_QUEUE Queue, _In_ PADR_JOB Job,
                        _Out_ PULONG Fence);
VOID AdrQueueFlush(_Inout_ PADR_ADAPTER Adapter, _In_ PADR_QUEUE Queue);
NTSTATUS AdrWait(_Inout_ PADR_ADAPTER Adapter, _In_ PADR_QUEUE Queue, _In_ ULONG Fence, _In_ ULONG Milliseconds,
                 _In_ BOOLEAN Interruptible);
NTSTATUS AdrWaitShared(_Inout_ PADR_ADAPTER Adapter, _Inout_ PADR_QUEUE Queue, _In_ PFN_NUMBER Memory,
                       _In_ ULONG Milliseconds, _In_ BOOLEAN Interruptible);
VOID AdrQueueClose(_Inout_ PADR_ADAPTER Adapter, _Inout_ PADR_QUEUE Queue);

/* protect.c */
VOID AdrProtectRegisters(_Inout_ PADR_ADAPTER Adapter);

/* client.c */
NTSTATUS AdrWatchMemory(_Inout_ PADR_ADAPTER Adapter);
VOID AdrForgetMemory(_Inout_ PADR_ADAPTER Adapter);
DRIVER_DISPATCH AdrCreate;
DRIVER_DISPATCH AdrCleanup;
DRIVER_DISPATCH AdrClose;
DRIVER_DISPATCH AdrDeviceControl;

FORCEINLINE
ULONG
AdrRead(
    _In_ const ADR_WINDOW *Window,
    _In_ ULONG Offset)
{
    NT_ASSERT(Offset < Window->Size);
    return READ_REGISTER_ULONG((volatile ULONG *)(Window->Base + Offset));
}

FORCEINLINE
VOID
AdrWrite(
    _In_ const ADR_WINDOW *Window,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    NT_ASSERT(Offset < Window->Size);
    WRITE_REGISTER_ULONG((volatile ULONG *)(Window->Base + Offset), Value);
}

FORCEINLINE
ULONG
AdrGpuRead(
    _In_ PADR_ADAPTER Adapter,
    _In_ ULONG Register)
{
    return AdrRead(&Adapter->Gpu, Register * sizeof(ULONG));
}

FORCEINLINE
VOID
AdrGpuWrite(
    _In_ PADR_ADAPTER Adapter,
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    AdrWrite(&Adapter->Gpu, Register * sizeof(ULONG), Value);
}

FORCEINLINE
VOID
AdrSleep(
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

FORCEINLINE
volatile ULONG *
AdrFence(
    _In_ PADR_ADAPTER Adapter)
{
    return (volatile ULONG *)(Adapter->Kernel + ADR_FENCE_OFFSET);
}

FORCEINLINE
BOOLEAN
AdrFenceReached(
    _In_ PADR_ADAPTER Adapter,
    _In_ ULONG Fence)
{
    return (LONG)(*AdrFence(Adapter) - Fence) >= 0;
}

FORCEINLINE
BOOLEAN
AdrQueueReached(
    _In_ PADR_QUEUE Queue,
    _In_ ULONG Fence)
{
    return (LONG)(ReadULongAcquire(&Queue->Finished) - Fence) >= 0;
}
