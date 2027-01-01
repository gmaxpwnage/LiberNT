/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Order of each client's work, the clients' turns on the engine and waits for its progress
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "adreno.h"

#define ADR_TURN_MS                 2
#define ADR_WAIT_SLICE_MS           20
#define ADR_EXIT_TIMEOUT_MS         500

/* Work that the engine is done with is no longer needed. All of it goes when nothing more will finish */
static
VOID
AdrForgetRunning(
    _Inout_ PADR_QUEUE Queue,
    _In_ ULONG Finished)
{
    ULONG Index, Fence;

    for (Index = 0; Index < ADR_ENGINE_JOBS; ++Index)
    {
        Fence = Queue->Started - Index;
        if (Queue->Running[Fence % ADR_ENGINE_JOBS] && (LONG)(Finished - Fence) >= 0)
        {
            ExFreePoolWithTag(Queue->Running[Fence % ADR_ENGINE_JOBS], ADR_TAG);
            Queue->Running[Fence % ADR_ENGINE_JOBS] = NULL;
        }
    }
}

VOID
AdrQueueInitialize(
    _Out_ PADR_QUEUE Queue)
{
    RtlZeroMemory(Queue, sizeof(*Queue));
    InitializeListHead(&Queue->Jobs);
    InitializeListHead(&Queue->Waiters);
}

/* Work under way always belongs to the active queue */
VOID
AdrQueueAdvance(
    _Inout_ PADR_ADAPTER Adapter)
{
    PADR_QUEUE Queue = Adapter->ActiveQueue;
    PADR_WAITER Waiter;
    PLIST_ENTRY Entry;
    ULONG Finished;

    if (!Queue)
        return;
    Finished = Queue->Finished;
    while (Finished != Queue->Started &&
           AdrFenceReached(Adapter, Queue->EngineFence[(Finished + 1) % ADR_ENGINE_JOBS]))
    {
        ++Finished;
    }
    if (Finished == Queue->Finished)
        return;
    AdrForgetRunning(Queue, Finished);
    WriteULongRelease(&Queue->Finished, Finished);
    for (Entry = Queue->Waiters.Flink; Entry != &Queue->Waiters; Entry = Entry->Flink)
    {
        Waiter = CONTAINING_RECORD(Entry, ADR_WAITER, Link);
        if (AdrQueueReached(Queue, Waiter->Fence))
            KeSetEvent(&Waiter->Event, IO_NO_INCREMENT, FALSE);
    }
}

/* A list of shared memory that was too long stands for all of it */
static
BOOLEAN
AdrJobsShare(
    _In_ const ADR_JOB *First,
    _In_ const ADR_JOB *Second)
{
    ULONG Index, Other;

    if (First->SharedCount > QCOM_ADRENO_MAX_SHARED || Second->SharedCount > QCOM_ADRENO_MAX_SHARED)
        return TRUE;
    for (Index = 0; Index < First->SharedCount; ++Index)
    {
        for (Other = 0; Other < Second->SharedCount; ++Other)
        {
            if (First->Shared[Index] == Second->Shared[Other])
                return TRUE;
        }
    }
    return FALSE;
}

/* A program that uses shared memory expects to find there what others drew before, so work on the same memory keeps
 * its order across the queues. The oldest of it never waits, so somebody can always go on */
static
BOOLEAN
AdrCanStart(
    _In_ PADR_ADAPTER Adapter,
    _In_ PADR_QUEUE Queue)
{
    PLIST_ENTRY Entry;
    PADR_JOB Job;

    if (IsListEmpty(&Queue->Jobs))
        return FALSE;
    Job = CONTAINING_RECORD(Queue->Jobs.Flink, ADR_JOB, Link);
    if (!Job->SharedCount)
        return TRUE;
    for (Entry = Adapter->SharedJobs.Flink; Entry != &Job->SharedLink; Entry = Entry->Flink)
    {
        if (AdrJobsShare(Job, CONTAINING_RECORD(Entry, ADR_JOB, SharedLink)))
            return FALSE;
    }
    return TRUE;
}

static
PADR_QUEUE
AdrNextQueue(
    _In_ PADR_ADAPTER Adapter)
{
    PLIST_ENTRY Entry;
    PADR_QUEUE Queue;

    for (Entry = Adapter->Waiting.Flink; Entry != &Adapter->Waiting; Entry = Entry->Flink)
    {
        Queue = CONTAINING_RECORD(Entry, ADR_QUEUE, Link);
        if (AdrCanStart(Adapter, Queue))
            return Queue;
    }
    return NULL;
}

static
BOOLEAN
AdrTurnIsOver(
    _In_ PADR_ADAPTER Adapter)
{
    LARGE_INTEGER Now, Frequency;

    Now = KeQueryPerformanceCounter(&Frequency);
    return Now.QuadPart - Adapter->TurnStart >= Frequency.QuadPart * ADR_TURN_MS / 1000;
}

/* Makes another queue active, or none. The work under way has to be done */
VOID
AdrQueueActivate(
    _Inout_ PADR_ADAPTER Adapter,
    _In_opt_ PADR_QUEUE Queue)
{
    if (Adapter->ActiveQueue && !IsListEmpty(&Adapter->ActiveQueue->Jobs))
        InsertTailList(&Adapter->Waiting, &Adapter->ActiveQueue->Link);
    if (Queue)
        RemoveEntryList(&Queue->Link);
    AdrBankSwitch(Adapter, ADR_BANK_GRAPHICS, Queue ? &Queue->Space : &Adapter->GraphicsSpace);
    Adapter->ActiveQueue = Queue;
    Adapter->TurnStart = KeQueryPerformanceCounter(NULL).QuadPart;
}

/* Adds up the time in which the engine had work. Called with the queues locked, whenever that changes */
VOID
AdrMeasure(
    _Inout_ PADR_ADAPTER Adapter)
{
    const LONGLONG Now = KeQueryPerformanceCounter(NULL).QuadPart;
    PADR_QUEUE Queue = Adapter->ActiveQueue;

    if (Adapter->Working)
        Adapter->WorkTime += Now - Adapter->MeasureTime;
    Adapter->MeasureTime = Now;
    Adapter->Working = Queue && Queue->Finished != Queue->Started;
}

/* Called with the queues locked, for new work and whenever work is done. The active queue goes on until its turn is
 * over, then the one that waits longest is next */
VOID
AdrFeedEngine(
    _Inout_ PADR_ADAPTER Adapter)
{
    PADR_QUEUE Queue, Next;
    BOOLEAN CanStart;
    PADR_JOB Job;

    AdrQueueAdvance(Adapter);
    while (!Adapter->Paused && !Adapter->Hung && !Adapter->Failed)
    {
        Queue = Adapter->ActiveQueue;
        CanStart = Queue && AdrCanStart(Adapter, Queue);
        Next = CanStart && !AdrTurnIsOver(Adapter) ? NULL : AdrNextQueue(Adapter);
        if (Next)
        {
            if (Queue && Queue->Finished != Queue->Started)
                break;
            AdrQueueActivate(Adapter, Next);
            Queue = Next;
        }
        else if (!CanStart || Queue->Started - Queue->Finished == ADR_ENGINE_JOBS)
        {
            break;
        }
        Job = CONTAINING_RECORD(RemoveHeadList(&Queue->Jobs), ADR_JOB, Link);
        if (Job->SharedCount)
            RemoveEntryList(&Job->SharedLink);
        Queue->EngineFence[(Queue->Started + 1) % ADR_ENGINE_JOBS] = AdrRingRun(Adapter, Job->Command, Job->Count);
        ++Queue->Started;
        ASSERT(!Queue->Running[Queue->Started % ADR_ENGINE_JOBS]);
        Queue->Running[Queue->Started % ADR_ENGINE_JOBS] = Job;
    }
    if (IsListEmpty(&Adapter->Waiting))
        Adapter->Contended = 0;
    else if (!Adapter->Contended)
        Adapter->Contended = KeQueryPerformanceCounter(NULL).QuadPart;
    AdrMeasure(Adapter);
}

/* Takes the job over when it succeeds */
NTSTATUS
AdrQueueSubmit(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_QUEUE Queue,
    _In_ PADR_JOB Job,
    _Out_ PULONG Fence)
{
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    if (Queue->Closed || Adapter->Failed)
    {
        Status = STATUS_DEVICE_NOT_READY;
    }
    else
    {
        if (IsListEmpty(&Queue->Jobs) && Queue != Adapter->ActiveQueue)
            InsertTailList(&Adapter->Waiting, &Queue->Link);
        Job->Queue = Queue;
        InsertTailList(&Queue->Jobs, &Job->Link);
        if (Job->SharedCount)
            InsertTailList(&Adapter->SharedJobs, &Job->SharedLink);
        *Fence = ++Queue->Submitted;
        AdrFeedEngine(Adapter);
        if (Adapter->Paused)
            KeSetEvent(&Adapter->WorkEvent, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    return Status;
}

/* Makes the engine forget the translations of memory that was just unmapped. The lock keeps restarts away */
VOID
AdrQueueFlush(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ PADR_QUEUE Queue)
{
    KIRQL Irql;

    ExAcquireFastMutex(&Adapter->Lock);
    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    if (Adapter->ActiveQueue == Queue)
        AdrBankFlush(Adapter, ADR_BANK_GRAPHICS);
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    ExReleaseFastMutex(&Adapter->Lock);
}

/* Restarts are up to the thread that watches the engine */
NTSTATUS
AdrWait(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ PADR_QUEUE Queue,
    _In_ ULONG Fence,
    _In_ ULONG Milliseconds,
    _In_ BOOLEAN Interruptible)
{
    LARGE_INTEGER Now, Frequency, Timeout;
    ADR_WAITER Waiter;
    LONGLONG End;
    BOOLEAN Reached;
    NTSTATUS Status;
    KIRQL Irql;

    if (AdrQueueReached(Queue, Fence))
        return STATUS_SUCCESS;
    Now = KeQueryPerformanceCounter(&Frequency);
    End = Now.QuadPart + Frequency.QuadPart * Milliseconds / 1000;
    KeInitializeEvent(&Waiter.Event, NotificationEvent, FALSE);
    Waiter.Fence = Fence;
    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    if (AdrQueueReached(Queue, Fence))
        KeSetEvent(&Waiter.Event, IO_NO_INCREMENT, FALSE);
    InsertTailList(&Queue->Waiters, &Waiter.Link);
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    for (;;)
    {
        if ((LONG)(Queue->Submitted - Fence) < 0)
            Status = STATUS_INVALID_PARAMETER;
        else if (Adapter->Failed)
            Status = STATUS_DEVICE_HARDWARE_ERROR;
        else if (Interruptible && PsIsThreadTerminating(PsGetCurrentThread()))
            Status = STATUS_THREAD_IS_TERMINATING;
        else if (Now.QuadPart >= End)
            Status = STATUS_IO_TIMEOUT;
        else
            Status = STATUS_SUCCESS;
        if (!NT_SUCCESS(Status))
            break;
        Timeout.QuadPart = min(End - Now.QuadPart, Frequency.QuadPart * ADR_WAIT_SLICE_MS / 1000);
        Timeout.QuadPart = -(Timeout.QuadPart * 10000000 / Frequency.QuadPart);
        if (KeWaitForSingleObject(&Waiter.Event, Executive, KernelMode, FALSE, &Timeout) == STATUS_SUCCESS)
            break;
        Now = KeQueryPerformanceCounter(NULL);
    }
    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    RemoveEntryList(&Waiter.Link);
    Reached = AdrQueueReached(Queue, Fence);
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    return Reached ? STATUS_SUCCESS : Status;
}

/* Whether other clients have work to do on the memory. Called with the queues locked */
static
BOOLEAN
AdrSharedIsBusy(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ PADR_QUEUE Queue,
    _In_ const ADR_JOB *Question)
{
    PLIST_ENTRY Entry;
    ULONG Index;
    PADR_JOB Job;

    AdrQueueAdvance(Adapter);
    if (Adapter->ActiveQueue && Adapter->ActiveQueue != Queue)
    {
        for (Index = 0; Index < ADR_ENGINE_JOBS; ++Index)
        {
            Job = Adapter->ActiveQueue->Running[Index];
            if (Job && AdrJobsShare(Job, Question))
                return TRUE;
        }
    }
    for (Entry = Adapter->SharedJobs.Flink; Entry != &Adapter->SharedJobs; Entry = Entry->Flink)
    {
        Job = CONTAINING_RECORD(Entry, ADR_JOB, SharedLink);
        if (Job->Queue != Queue && AdrJobsShare(Job, Question))
            return TRUE;
    }
    return FALSE;
}

/* Waits for what the other clients were going to do with shared memory until now. Work on the same memory keeps its
 * order, so that is done when the client's own work without any commands is done */
NTSTATUS
AdrWaitShared(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_QUEUE Queue,
    _In_ PFN_NUMBER Memory,
    _In_ ULONG Milliseconds,
    _In_ BOOLEAN Interruptible)
{
    PADR_JOB Job;
    BOOLEAN Busy;
    ULONG Fence;
    NTSTATUS Status;
    KIRQL Irql;

    Job = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Job) + sizeof(Job->Shared[0]), ADR_TAG);
    if (!Job)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Job, sizeof(*Job));
    Job->Shared = (PPFN_NUMBER)(Job + 1);
    Job->Shared[0] = Memory;
    Job->SharedCount = 1;
    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    Busy = AdrSharedIsBusy(Adapter, Queue, Job);
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    Status = !Busy ? STATUS_SUCCESS : Milliseconds ? AdrQueueSubmit(Adapter, Queue, Job, &Fence) : STATUS_IO_TIMEOUT;
    if (!Busy || !Milliseconds || !NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Job, ADR_TAG);
        return Status;
    }
    return AdrWait(Adapter, Queue, Fence, Milliseconds, Interruptible);
}

/* The client is gone: work that the engine was not given yet is dropped, and what is under way gets a moment to end.
 * Afterwards the engine no longer uses the client's memory */
VOID
AdrQueueClose(
    _Inout_ PADR_ADAPTER Adapter,
    _Inout_ PADR_QUEUE Queue)
{
    PADR_JOB Job;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    Queue->Closed = TRUE;
    if (!IsListEmpty(&Queue->Jobs) && Queue != Adapter->ActiveQueue)
        RemoveEntryList(&Queue->Link);
    while (!IsListEmpty(&Queue->Jobs))
    {
        Job = CONTAINING_RECORD(RemoveHeadList(&Queue->Jobs), ADR_JOB, Link);
        if (Job->SharedCount)
            RemoveEntryList(&Job->SharedLink);
        ExFreePoolWithTag(Job, ADR_TAG);
    }
    Queue->Submitted = Queue->Started;
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);

    /* Only one queue has work under way, so there is never a second one to abandon */
    if (AdrWait(Adapter, Queue, Queue->Submitted, ADR_EXIT_TIMEOUT_MS, FALSE) == STATUS_IO_TIMEOUT)
    {
        InterlockedExchangePointer((PVOID volatile *)&Adapter->AbandonedQueue, Queue);
        KeSetEvent(&Adapter->HangEvent, IO_NO_INCREMENT, FALSE);
        AdrWait(Adapter, Queue, Queue->Submitted, MAXULONG, FALSE);
        InterlockedExchangePointer((PVOID volatile *)&Adapter->AbandonedQueue, NULL);
    }

    ExAcquireFastMutex(&Adapter->Lock);
    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    if (Adapter->ActiveQueue == Queue)
        AdrQueueActivate(Adapter, NULL);
    AdrForgetRunning(Queue, Queue->Started);
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    ExReleaseFastMutex(&Adapter->Lock);
}
