/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Adreno driver switches a graphics block without work off, and on again for the next work
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#include <hostrt.h>
#include <stdlib.h>
#include <sys/mman.h>
#include "drivers/directx/qcomadreno/queue.c"

#define _ARM64_BARRIER_SY       15
#define __dsb(Kind)             ((VOID)(Kind))

/* The secure call is not part of this test and names registers that the host may not have */
#define __asm__(Name)
#define __volatile__(...) ("")
#include "drivers/directx/qcomadreno/engine.c"
#undef __volatile__
#undef __asm__

#define GPU_SIZE    0x40000
#define TICKS       1000000

typedef enum _DAMAGE
{
    Nothing,
    NoPowerDown,
    NoPowerUp,
    NoStart,
    NoPowerCycle
} DAMAGE;

static ADR_ADAPTER Adapter;
static ADR_QUEUE Queue;
static ULONG Kernel[ADR_KERNEL_SIZE / sizeof(ULONG)];
static PUCHAR Registers;
static BOOLEAN Powered;
static DAMAGE Damage;
static LONGLONG Clock, LastWork;
static ULONG PowerUps, PowerDowns, PowerCycles, Steps, Jobs, JobsWanted, EarlyOffs;
static ULONG Fence;

ULONG __cdecl DbgPrint(PCSTR Format, ...)
{
    return 0;
}

LARGE_INTEGER NTAPI KeQueryPerformanceCounter(PLARGE_INTEGER Frequency)
{
    LARGE_INTEGER Now;

    if (Frequency)
        Frequency->QuadPart = TICKS;
    Now.QuadPart = Clock;
    return Now;
}

PVOID NTAPI ExAllocatePoolWithTag(POOL_TYPE Type, SIZE_T Bytes, ULONG Tag)
{
    return malloc(Bytes);
}

VOID NTAPI ExFreePoolWithTag(PVOID Memory, ULONG Tag)
{
    free(Memory);
}

BOOLEAN NTAPI PsIsThreadTerminating(PETHREAD Thread)
{
    return FALSE;
}

/* Registers of a block without power hang the machine: here they end the test */
static VOID SetPower(BOOLEAN On)
{
    HOST_CHECK(!mprotect(Registers, GPU_SIZE * sizeof(ULONG), On ? PROT_READ | PROT_WRITE : PROT_NONE));
    Powered = On;
}

NTSTATUS AdrPowerDown(PADR_ADAPTER Owner)
{
    HOST_CHECK_MSG(AdrFenceReached(Owner, Owner->Submitted), "switched off with work under way");
    HOST_CHECK_MSG(Owner->Paused && !Owner->ActiveQueue, "switched off while work could start");
    HOST_CHECK_MSG(!AdrGpuRead(Owner, ADR_RBBM_INT_0_MASK), "switched off with interrupts");
    HOST_CHECK_MSG(!AdrGpuRead(Owner, ADR_GBIF_HALT), "the management processor cannot reach its memory");
    if (Clock - LastWork < (LONGLONG)TICKS * ADR_POWER_DOWN_MS / 1000)
        ++EarlyOffs;
    ++PowerDowns;
    SetPower(FALSE);
    return Damage == NoPowerDown ? STATUS_IO_TIMEOUT : STATUS_SUCCESS;
}

NTSTATUS AdrPowerUp(PADR_ADAPTER Owner)
{
    HOST_CHECK_MSG(!Powered, "switched on twice");
    ++PowerUps;
    if (Damage == NoPowerUp || Damage == NoPowerCycle)
        return STATUS_IO_TIMEOUT;
    SetPower(TRUE);
    return STATUS_SUCCESS;
}

NTSTATUS AdrPowerCycle(PADR_ADAPTER Owner)
{
    HOST_CHECK_MSG(Owner->PoweredDown, "restarted while registers could be read");
    ++PowerCycles;
    if (Damage == NoPowerCycle)
        return STATUS_IO_TIMEOUT;
    Damage = Nothing;
    SetPower(TRUE);
    return STATUS_SUCCESS;
}

NTSTATUS AdrShadersOn(PADR_ADAPTER Owner) { return STATUS_SUCCESS; }
VOID AdrProtectRegisters(PADR_ADAPTER Owner) { AdrGpuWrite(Owner, ADR_RBBM_INT_0_MASK, 0); }
VOID AdrBankStart(PADR_ADAPTER Owner, ULONG Bank, ULONG Stream, PADR_SPACE Space) { }
VOID AdrBankSwitch(PADR_ADAPTER Owner, ULONG Bank, PADR_SPACE Space) { }
VOID AdrBankFlush(PADR_ADAPTER Owner, ULONG Bank) { }
ULONG AdrBankReportFault(PADR_ADAPTER Owner, ULONG Bank) { return 0; }
VOID AdrFollowLoad(PADR_ADAPTER Owner) { Owner->Level = 1; }
NTSTATUS AdrSpaceMap(PADR_SPACE Space, ULONG Address, PMDL Mdl, ULONG Offset, ULONG Length, ULONG64 Access) { return STATUS_SUCCESS; }
VOID AdrSpaceUnmap(PADR_SPACE Space, ULONG Address, ULONG Length) { }
PMDL AdrAllocatePages(SIZE_T Size, MEMORY_CACHING_TYPE Caching) { return NULL; }
VOID AdrFreePages(PMDL Mdl) { }

/* The engine does what it was given, if it runs */
static VOID Work(VOID)
{
    if (!Powered || Damage == NoStart || AdrFenceReached(&Adapter, Adapter.Submitted))
        return;
    AdrFence(&Adapter)[1] = ADR_TEST_VALUE;
    *AdrFence(&Adapter) = Adapter.Submitted;
    LastWork = Clock;
}

static VOID Submit(VOID)
{
    PADR_JOB Job = calloc(1, sizeof(*Job));
    NTSTATUS Status;

    Job->Queue = &Queue;
    Status = AdrQueueSubmit(&Adapter, &Queue, Job, &Fence);
    if (!NT_SUCCESS(Status))
    {
        free(Job);
        HOST_CHECK_MSG(Adapter.Failed, "work was refused");
        Adapter.Stopping = TRUE;
        return;
    }
    ++Jobs;
}

/* Time passes here, and programs hand in work while the driver's thread waits */
NTSTATUS KeWaitForSingleObject(PVOID Object, KWAIT_REASON Reason, KPROCESSOR_MODE Mode, BOOLEAN Alertable,
                               PLARGE_INTEGER Timeout)
{
    PKEVENT Event = Object;

    if (++Steps > 100000)
    {
        HOST_CHECK_MSG(FALSE, "the driver does not get anywhere");
        exit(1);
    }
    if (Object == &Adapter.FenceEvent || Object == &Adapter.HangEvent)
        Work();
    if (Event->Header.SignalState)
    {
        if (Object != &Adapter.FenceEvent)
            Event->Header.SignalState = 0;
        return STATUS_SUCCESS;
    }
    if (Object == &Adapter.WorkEvent)
    {
        HOST_CHECK_MSG(Powered || !AdrInterrupt(NULL, &Adapter), "took an interrupt without power");
        HOST_CHECK_MSG(Jobs < 2 || Adapter.Failed || AdrQueueReached(&Queue, Fence), "the work was forgotten");
        if (Timeout && !(rand() % 4))
        {
            /* Before the time is over */
            Clock += -Timeout->QuadPart / 10 / 2;
        }
        else if (Timeout)
        {
            Clock += -Timeout->QuadPart / 10;
            return STATUS_TIMEOUT;
        }
        if (Jobs == JobsWanted || (!Timeout && Powered && Jobs))
            Adapter.Stopping = TRUE;
        else
            Submit();
        HOST_CHECK_MSG(Event->Header.SignalState || Adapter.Stopping, "the driver was not told about the work");
        Event->Header.SignalState = 0;
        return STATUS_SUCCESS;
    }
    Clock += Timeout ? -Timeout->QuadPart / 10 : 1000;
    return STATUS_TIMEOUT;
}

int main(void)
{
    ULONG Index;

    Registers = mmap(NULL, GPU_SIZE * sizeof(ULONG), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    HOST_CHECK(Registers != MAP_FAILED);
    for (Index = Nothing; Index <= NoPowerCycle; ++Index)
    {
        srand(Index);
        RtlZeroMemory(&Adapter, sizeof(Adapter));
        RtlZeroMemory(Kernel, sizeof(Kernel));
        PowerUps = PowerDowns = PowerCycles = Steps = Jobs = EarlyOffs = 0;
        JobsWanted = 200;
        Damage = Index;
        Clock = TICKS;
        LastWork = Clock;
        SetPower(TRUE);
        RtlZeroMemory(Registers, GPU_SIZE * sizeof(ULONG));
        Adapter.Kernel = (PUCHAR)Kernel;
        Adapter.Gpu.Base = Registers;
        Adapter.Gpu.Size = GPU_SIZE * sizeof(ULONG);
        Adapter.Level = 1;
        Adapter.Report.State = QcomAdrenoReady;
        AdrGpuWrite(&Adapter, ADR_RBBM_GBIF_HALT_ACK, 3);
        AdrGpuWrite(&Adapter, ADR_GBIF_HALT_ACK, 3);
        KeInitializeSpinLock(&Adapter.QueueLock);
        ExInitializeFastMutex(&Adapter.Lock);
        InitializeListHead(&Adapter.Waiting);
        InitializeListHead(&Adapter.SharedJobs);
        KeInitializeEvent(&Adapter.FenceEvent, NotificationEvent, FALSE);
        KeInitializeEvent(&Adapter.WorkEvent, SynchronizationEvent, FALSE);
        KeInitializeEvent(&Adapter.HangEvent, SynchronizationEvent, FALSE);
        AdrQueueInitialize(&Queue);
        AdrWatchEngine(&Adapter);

        HOST_CHECK_MSG(!EarlyOffs, "%u: switched off %u times right after work", Index, EarlyOffs);
        HOST_CHECK_MSG(PowerDowns, "%u: never switched off", Index);
        switch (Index)
        {
            case Nothing:
                HOST_CHECK_MSG(!Adapter.Failed && Jobs == JobsWanted, "%u jobs, failed %d", Jobs, (int)Adapter.Failed);
                HOST_CHECK_MSG(PowerDowns > 20, "switched off %u times", PowerDowns);
                HOST_CHECK_MSG(PowerDowns - PowerUps <= 1, "off %u times, on %u times", PowerDowns, PowerUps);
                HOST_CHECK(Adapter.Report.Sleeps == PowerDowns && !PowerCycles);
                break;
            case NoPowerDown:
                HOST_CHECK_MSG(PowerDowns == 1 && PowerUps == 1 && !Adapter.Failed, "%u, %u", PowerDowns, PowerUps);
                HOST_CHECK(Jobs && AdrQueueReached(&Queue, Fence));
                break;
            case NoPowerCycle:
                HOST_CHECK_MSG(Adapter.Failed && PowerUps == 1, "failed %d, on %u times", (int)Adapter.Failed, PowerUps);
                break;
            default:
                /* It works again, and that is not tried a second time */
                HOST_CHECK_MSG(!Adapter.Failed && PowerCycles == 1 && PowerDowns == 1, "%u: failed %d, %u restarts, off %u times",
                               Index, (int)Adapter.Failed, PowerCycles, PowerDowns);
                HOST_CHECK(Jobs && AdrQueueReached(&Queue, Fence));
                break;
        }
    }
    return HOST_CHECK_DONE();
}
