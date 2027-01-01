/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Adreno driver keeps each client's work in order, apart from others', and gives everyone a turn
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#include "drivers/directx/qcomadreno/queue.c"
#include <hostrt.h>
#include <stdlib.h>

#define CLIENTS     5
#define SURFACES    6
#define STEPS       300000
#define TICKS       1000000
#define FIRST       0xffffff00
#define EVERYTHING  ((1 << SURFACES) - 1)
#define SURFACE(Index)  (0x90000 + (Index))

typedef struct _WORK
{
    ULONG Client;
    ULONG Number;
    ULONG Fence;
} WORK;

/* Work on shared memory in the order in which it was handed in */
typedef struct _USE
{
    ULONG Client;
    ULONG Number;
    ULONG Surfaces;
    BOOLEAN Waiting;
} USE;

static ULONG Kernel[ADR_KERNEL_SIZE / sizeof(ULONG)];
static ADR_ADAPTER Adapter;
static ADR_QUEUE Queue[CLIENTS];
/* Of the simulated engine: what it was given and has not finished, and the address space it uses */
static WORK Ring[ADR_ENGINE_JOBS + 1];
static ULONG RingCount, Switches, Flushes, Restarts, Questions;
static LONG Allocations;
static PADR_SPACE Bank;
static LONGLONG Clock;
/* The engine goes on in the middle of the driver's work, or once right after somebody asked, or it is stuck */
static BOOLEAN Restless, Hasty, Stuck, Terminating, Interrupt;
/* Of each client: the last work that was handed in, given to the engine and done */
static ULONG Handed[CLIENTS], Given[CLIENTS], Done[CLIENTS], Longest[CLIENTS];
static LONGLONG Since[CLIENTS];
static USE Use[STEPS];
static ULONG Uses, OldestUse;

ULONG __cdecl DbgPrint(PCSTR Format, ...)
{
    return 0;
}

/* The engine ends its first work. The interrupt may come later */
static VOID Finish(VOID)
{
    Interrupt = TRUE;
    Done[Ring[0].Client] = Ring[0].Number;
    *AdrFence(&Adapter) = Ring[0].Fence;
    RtlMoveMemory(Ring, Ring + 1, --RingCount * sizeof(Ring[0]));
}

static VOID Feed(VOID)
{
    KIRQL Irql;

    Interrupt = FALSE;
    KeAcquireSpinLock(&Adapter.QueueLock, &Irql);
    AdrFeedEngine(&Adapter);
    KeReleaseSpinLock(&Adapter.QueueLock, Irql);
}

LARGE_INTEGER NTAPI KeQueryPerformanceCounter(PLARGE_INTEGER Frequency)
{
    LARGE_INTEGER Now;

    if (Hasty)
    {
        Hasty = FALSE;
        Finish();
        Feed();
    }
    if (Restless && !Stuck && RingCount && !(rand() % 4))
        Finish();
    if (Frequency)
        Frequency->QuadPart = TICKS;
    Now.QuadPart = Clock;
    return Now;
}

PVOID NTAPI ExAllocatePoolWithTag(POOL_TYPE Type, SIZE_T Bytes, ULONG Tag)
{
    ++Allocations;
    return malloc(Bytes);
}

VOID NTAPI ExFreePoolWithTag(PVOID Memory, ULONG Tag)
{
    --Allocations;
    free(Memory);
}

BOOLEAN NTAPI PsIsThreadTerminating(PETHREAD Thread)
{
    return Terminating;
}

VOID AdrBankSwitch(PADR_ADAPTER Owner, ULONG Index, PADR_SPACE Space)
{
    HOST_CHECK_MSG(!RingCount, "the address space changed under running work");
    Bank = Space;
    ++Switches;
}

VOID AdrBankFlush(PADR_ADAPTER Owner, ULONG Index)
{
    ++Flushes;
}

/* The first command carries the client and the number of the work */
ULONG AdrRingRun(PADR_ADAPTER Owner, const QCOM_ADRENO_COMMAND *Command, ULONG Count)
{
    WORK *Work = &Ring[RingCount++];
    ULONG Mine, Index;

    if (!Count)
    {
        Work->Client = (ULONG)(Adapter.ActiveQueue - Queue);
        Work->Number = Given[Work->Client];
        Work->Fence = ++Adapter.Submitted;
        ++Questions;
        return Work->Fence;
    }
    Work->Client = Command[0].Reserved;
    Work->Number = Command[0].Dwords;
    Work->Fence = ++Adapter.Submitted;
    HOST_CHECK_MSG(RingCount <= ADR_ENGINE_JOBS, "the engine holds too much");
    HOST_CHECK_MSG(!Adapter.Paused && !Adapter.Hung && !Adapter.Failed, "a stopped engine got work");
    HOST_CHECK_MSG(Count == 1 + Work->Number % 7, "the commands changed");
    HOST_CHECK_MSG(Bank == &Queue[Work->Client].Space, "work runs in another client's address space");
    HOST_CHECK_MSG(Work->Number == ++Given[Work->Client], "work changed its order");
    for (Mine = OldestUse; Mine < Uses; ++Mine)
    {
        if (Use[Mine].Waiting && Use[Mine].Client == Work->Client && Use[Mine].Number == Work->Number)
            break;
    }
    if (Mine < Uses)
    {
        for (Index = OldestUse; Index < Mine; ++Index)
            HOST_CHECK_MSG(!Use[Index].Waiting || !(Use[Index].Surfaces & Use[Mine].Surfaces),
                           "work overtook older work on the same surface");
        Use[Mine].Waiting = FALSE;
    }
    while (OldestUse < Uses && !Use[OldestUse].Waiting)
        ++OldestUse;
    if (Clock - Since[Work->Client] > Longest[Work->Client])
        Longest[Work->Client] = (ULONG)(Clock - Since[Work->Client]);
    Since[Work->Client] = Clock;
    return Work->Fence;
}

static VOID StartClient(ULONG Client, ULONG Fence)
{
    AdrQueueInitialize(&Queue[Client]);
    Queue[Client].Finished = Queue[Client].Started = Queue[Client].Submitted = Fence;
    Handed[Client] = Given[Client] = Done[Client] = Longest[Client] = 0;
}

static VOID Start(ULONG Fence)
{
    ULONG Index;

    HOST_CHECK_MSG(!Allocations, "work was not freed");
    RtlZeroMemory(&Adapter, sizeof(Adapter));
    Adapter.Kernel = (PUCHAR)Kernel;
    Adapter.Submitted = Fence;
    *AdrFence(&Adapter) = Fence;
    InitializeListHead(&Adapter.Waiting);
    InitializeListHead(&Adapter.SharedJobs);
    KeInitializeSpinLock(&Adapter.QueueLock);
    ExInitializeFastMutex(&Adapter.Lock);
    KeInitializeEvent(&Adapter.HangEvent, SynchronizationEvent, FALSE);
    Bank = &Adapter.GraphicsSpace;
    RingCount = Switches = Flushes = Restarts = Questions = Uses = OldestUse = 0;
    Restless = Stuck = Terminating = FALSE;
    for (Index = 0; Index < CLIENTS; ++Index)
        StartClient(Index, Fence);
}

static VOID Restart(VOID)
{
    KIRQL Irql;

    while (RingCount)
        Finish();
    KeAcquireSpinLock(&Adapter.QueueLock, &Irql);
    AdrQueueAdvance(&Adapter);
    AdrQueueActivate(&Adapter, NULL);
    AdrFeedEngine(&Adapter);
    KeReleaseSpinLock(&Adapter.QueueLock, Irql);
    ++Restarts;
}

/* While somebody waits, the engine works and the thread that watches it does its duty */
NTSTATUS NTAPI KeWaitForSingleObject(PVOID Object, KWAIT_REASON Reason, KPROCESSOR_MODE Mode, BOOLEAN Alertable,
                                     PLARGE_INTEGER Timeout)
{
    HOST_CHECK_MSG(Timeout && Timeout->QuadPart <= 0 && Timeout->QuadPart >= -10000LL * ADR_WAIT_SLICE_MS,
                   "a wait is too long to notice the end of its thread");
    if (KeReadStateEvent(Object))
        return STATUS_SUCCESS;
    Clock += -Timeout->QuadPart * TICKS / 10000000;
    if (Adapter.AbandonedQueue && Adapter.AbandonedQueue == Adapter.ActiveQueue)
    {
        HOST_CHECK_MSG(KeReadStateEvent(&Adapter.HangEvent), "nobody was told of abandoned work");
        KeClearEvent(&Adapter.HangEvent);
        Restart();
    }
    else if (!Stuck)
    {
        if (RingCount)
            Finish();
        if (Interrupt)
            Feed();
    }
    return KeReadStateEvent(Object) ? STATUS_SUCCESS : STATUS_TIMEOUT;
}

static PADR_JOB MakeJob(ULONG Client, ULONG Number, ULONG Surfaces)
{
    ULONG Count = 1 + Number % 7, Index;
    PADR_JOB Job = ExAllocatePoolWithTag(NonPagedPoolNx, FIELD_OFFSET(ADR_JOB, Command) +
                                         Count * sizeof(Job->Command[0]) + SURFACES * sizeof(PFN_NUMBER), ADR_TAG);

    Job->Count = Count;
    Job->Command[0].Reserved = Client;
    Job->Command[0].Dwords = Number;
    Job->Shared = (PPFN_NUMBER)&Job->Command[Count];
    Job->SharedCount = 0;
    for (Index = 0; Index < SURFACES; ++Index)
    {
        if (Surfaces & (1 << Index))
            Job->Shared[Job->SharedCount++] = SURFACE(Index);
    }
    if (Surfaces == EVERYTHING)
        Job->SharedCount = QCOM_ADRENO_MAX_SHARED + 1;
    return Job;
}

static VOID Submit(ULONG Client, ULONG Surfaces)
{
    PADR_JOB Job = MakeJob(Client, ++Handed[Client], Surfaces);
    ULONG Before = Queue[Client].Submitted, Fence = 0;

    if (Handed[Client] - 1 == Given[Client])
        Since[Client] = Clock;
    if (Surfaces)
        Use[Uses++] = (USE){ Client, Handed[Client], Surfaces, TRUE };
    HOST_CHECK(NT_SUCCESS(AdrQueueSubmit(&Adapter, &Queue[Client], Job, &Fence)));
    HOST_CHECK_MSG(Fence == Before + 1, "fences skip numbers");
}

static VOID Close(ULONG Client)
{
    ULONG Index;

    for (Index = OldestUse; Index < Uses; ++Index)
    {
        if (Use[Index].Client == Client)
            Use[Index].Waiting = FALSE;
    }
    AdrQueueClose(&Adapter, &Queue[Client]);
    HOST_CHECK_MSG(Bank != &Queue[Client].Space && Adapter.ActiveQueue != &Queue[Client],
                   "the engine still uses a closed address space");
    HOST_CHECK_MSG(Given[Client] == Done[Client] && IsListEmpty(&Queue[Client].Waiters),
                   "a client ended before its work");
    HOST_CHECK(!Adapter.AbandonedQueue);
}

static VOID Drain(VOID)
{
    do
    {
        Feed();
        if (RingCount)
            Finish();
    } while (Interrupt);
    HOST_CHECK_MSG(IsListEmpty(&Adapter.Waiting) && IsListEmpty(&Adapter.SharedJobs), "work was forgotten");
    HOST_CHECK(!Adapter.Contended);
}

static VOID CheckFences(VOID)
{
    ULONG Index;

    for (Index = 0; Index < CLIENTS; ++Index)
    {
        HOST_CHECK_MSG(Queue[Index].Finished - FIRST <= Done[Index], "a fence was reached too early");
        HOST_CHECK(Queue[Index].Started - FIRST == Given[Index]);
        HOST_CHECK(Queue[Index].Submitted - FIRST == Handed[Index]);
    }
}

/* Everybody hands in work at random, close to the point where the counters wrap */
static VOID TestRandom(ULONG Seed)
{
    ULONG Step, Index, Surfaces;

    srand(Seed);
    Start(FIRST);
    Restless = TRUE;
    for (Step = 0; Step < STEPS; ++Step)
    {
        Clock += 1 + rand() % 700;
        Index = rand() % CLIENTS;
        switch (rand() % 4)
        {
            case 0:
            case 1:
                Surfaces = rand() % 3 ? 0 : rand() % 50 ? (1 << rand() % SURFACES) | (1 << rand() % SURFACES) : EVERYTHING;
                if (Handed[Index] - Done[Index] < 2U << Index)
                    Submit(Index, Surfaces);
                break;
            case 2:
                if (RingCount)
                    Finish();
                break;
            case 3:
                Feed();
                break;
        }
        if (!(rand() % 500))
        {
            Stuck = !(rand() % 4);
            Close(Index);
            Stuck = FALSE;
            StartClient(Index, FIRST);
        }
        CheckFences();
    }
    HOST_CHECK_MSG(Restarts > 10, "nobody was stuck");
    Drain();
    for (Index = 0; Index < CLIENTS; ++Index)
    {
        HOST_CHECK_MSG(Done[Index] == Handed[Index], "work was forgotten");
        HOST_CHECK(AdrQueueReached(&Queue[Index], FIRST + Done[Index]));
        HOST_CHECK(!AdrQueueReached(&Queue[Index], FIRST + Done[Index] + 1));
    }
}

/* One client always has far more to do than the engine can take, and another hands in single works */
static VOID TestTurns(VOID)
{
    ULONG Step;

    Start(0);
    Clock = TICKS;
    for (Step = 0; Step < 2000; ++Step)
    {
        while (Handed[0] - Given[0] < 20)
            Submit(0, 0);
        if (Step % 10 == 5)
        {
            Submit(1, 0);
            HOST_CHECK_MSG(Adapter.Contended == Clock, "nobody notices that a client waits");
        }
        Clock += TICKS / 1000;
        Finish();
        Feed();
        HOST_CHECK_MSG(RingCount, "the engine ran empty although work waits");
    }
    HOST_CHECK_MSG(Longest[1] <= ADR_ENGINE_JOBS * TICKS / 1000, "the second client waited longer than it had to");
    HOST_CHECK_MSG(Done[0] > 1700 && Done[1] >= 199, "a client got too little");
    HOST_CHECK_MSG(Switches >= 398 && Switches <= 402, "turns are too short or too long");
    Drain();

    /* Clients that never end share by time, not by work */
    Start(0);
    for (Step = 0; Step < 6000; ++Step)
    {
        while (Handed[0] - Given[0] < 20)
            Submit(0, 0);
        while (Handed[1] - Given[1] < 3)
            Submit(1, 0);
        while (Handed[2] - Given[2] < 1)
            Submit(2, 0);
        Clock += TICKS / 10000;
        Finish();
        Feed();
    }
    HOST_CHECK_MSG(Done[0] > 1700 && Done[1] > 1700 && Done[2] > 1700, "busy clients do not share");
    HOST_CHECK_MSG(Switches < 330, "busy clients change places too often");
    Drain();
}

static VOID TestShared(VOID)
{
    Start(0);
    Submit(0, 0);
    Submit(0, 0);
    Submit(0, 0);
    Submit(0, 1);
    Submit(1, 1);
    Submit(2, 0);
    Submit(3, 2);
    Submit(4, EVERYTHING);
    Submit(3, 0);
    Clock += TICKS;
    Finish();
    Feed();
    Finish();
    Feed();
    HOST_CHECK_MSG(RingCount == 1 && Ring[0].Client == 2, "free work waits for shared work");
    Finish();
    Feed();
    HOST_CHECK_MSG(RingCount == 2 && Ring[0].Client == 3, "work on another surface waits");
    Finish();
    Finish();
    Feed();
    HOST_CHECK_MSG(RingCount == 2 && Ring[0].Client == 0, "the surface's first user does not get its turn");
    Finish();
    Finish();
    Feed();
    HOST_CHECK_MSG(RingCount == 1 && Ring[0].Client == 1, "the surface's second user does not follow");
    Finish();
    Feed();
    HOST_CHECK_MSG(RingCount == 1 && Ring[0].Client == 4, "work on all surfaces does not follow");
    Drain();

    /* The end of a client lets those go on who waited for its work */
    Start(0);
    Submit(0, 0);
    Submit(0, 0);
    Submit(1, 4);
    Submit(2, 4);
    Close(1);
    Finish();
    Finish();
    Feed();
    HOST_CHECK(RingCount == 1 && Ring[0].Client == 2);
    Drain();
}

static VOID TestWaits(VOID)
{
    PADR_JOB Job;
    ULONG Fence;

    Start(5);
    Submit(0, 0);
    Submit(0, 0);
    Submit(0, 0);
    Submit(1, 0);
    Clock = 0;
    HOST_CHECK(AdrWait(&Adapter, &Queue[0], 5, 0, TRUE) == STATUS_SUCCESS);
    HOST_CHECK(AdrWait(&Adapter, &Queue[0], 5 - 256, MAXULONG, TRUE) == STATUS_SUCCESS);
    HOST_CHECK_MSG(AdrWait(&Adapter, &Queue[0], 6, 0, TRUE) == STATUS_IO_TIMEOUT && !Clock, "a question became a wait");
    HOST_CHECK_MSG(AdrWait(&Adapter, &Queue[0], 9, 100, TRUE) == STATUS_INVALID_PARAMETER,
                   "a wait for work that does not exist");
    Stuck = TRUE;
    HOST_CHECK(AdrWait(&Adapter, &Queue[0], 6, 50, TRUE) == STATUS_IO_TIMEOUT);
    HOST_CHECK_MSG(Clock == TICKS * 50 / 1000, "a wait took too long");
    Terminating = TRUE;
    HOST_CHECK(AdrWait(&Adapter, &Queue[0], 6, MAXULONG, TRUE) == STATUS_THREAD_IS_TERMINATING);
    HOST_CHECK(AdrWait(&Adapter, &Queue[0], 6, 50, FALSE) == STATUS_IO_TIMEOUT);
    Stuck = Terminating = FALSE;
    HOST_CHECK(AdrWait(&Adapter, &Queue[0], 8, MAXULONG, TRUE) == STATUS_SUCCESS && Done[0] == 3);
    HOST_CHECK(AdrWait(&Adapter, &Queue[1], 6, MAXULONG, TRUE) == STATUS_SUCCESS);
    Clock = 0;
    Submit(1, 0);
    Hasty = TRUE;
    HOST_CHECK_MSG(AdrWait(&Adapter, &Queue[1], 7, MAXULONG, TRUE) == STATUS_SUCCESS && !Clock,
                   "a wait missed its fence");
    HOST_CHECK(IsListEmpty(&Queue[0].Waiters) && IsListEmpty(&Queue[1].Waiters));

    AdrQueueFlush(&Adapter, &Queue[0]);
    HOST_CHECK(!Flushes);
    AdrQueueFlush(&Adapter, &Queue[1]);
    HOST_CHECK(Flushes == 1);
    Close(1);
    HOST_CHECK(Bank == &Adapter.GraphicsSpace && !Adapter.ActiveQueue);
    Job = MakeJob(1, 3, 0);
    HOST_CHECK_MSG(AdrQueueSubmit(&Adapter, &Queue[1], Job, &Fence) == STATUS_DEVICE_NOT_READY,
                   "a closed queue took work");
    ExFreePoolWithTag(Job, ADR_TAG);

    /* Work under way gets half a second, and the rest is dropped */
    Submit(0, 0);
    Submit(0, 0);
    Submit(0, 0);
    Submit(2, 0);
    Stuck = TRUE;
    Clock = 0;
    Close(0);
    HOST_CHECK_MSG(Restarts == 1 && Clock > TICKS / 2 && Clock < TICKS * 6 / 10, "abandoned work took too long");
    HOST_CHECK_MSG(Given[0] == 5 && RingCount == 1 && Ring[0].Client == 2, "abandoned work holds others up");
    Adapter.Failed = TRUE;
    HOST_CHECK(AdrWait(&Adapter, &Queue[2], 6, MAXULONG, TRUE) == STATUS_DEVICE_HARDWARE_ERROR);
    Adapter.Failed = FALSE;
    Drain();
}

/* A restart ends the work under way, and nothing starts until it is over */
static VOID TestRestart(VOID)
{
    ULONG Index;

    Start(0);
    for (Index = 0; Index < 5; ++Index)
        Submit(2, 0);
    Submit(3, 0);
    Adapter.Paused = TRUE;
    while (RingCount)
        Finish();
    AdrQueueAdvance(&Adapter);
    AdrQueueActivate(&Adapter, NULL);
    HOST_CHECK(Queue[2].Finished == ADR_ENGINE_JOBS);
    Submit(4, 0);
    Submit(2, 0);
    Feed();
    HOST_CHECK(!RingCount);
    Adapter.Paused = FALSE;
    Adapter.Hung = TRUE;
    Feed();
    HOST_CHECK(!RingCount);
    Adapter.Hung = FALSE;
    Drain();
    HOST_CHECK_MSG(Done[2] == 6 && Done[3] == 1 && Done[4] == 1, "work was lost with the restart");
}

/* The processor may use a surface when everybody's work on it is done, and asks without delay when it is free */
static VOID TestProcessor(VOID)
{
    Start(0);
    Clock = 0;
    HOST_CHECK(AdrWaitShared(&Adapter, &Queue[0], SURFACE(0), 100, TRUE) == STATUS_SUCCESS);
    Submit(1, 2);
    Submit(0, 1);
    HOST_CHECK_MSG(AdrWaitShared(&Adapter, &Queue[0], SURFACE(0), 100, TRUE) == STATUS_SUCCESS && !Clock && !Questions,
                   "a free surface costs time");
    HOST_CHECK_MSG(AdrWaitShared(&Adapter, &Queue[2], SURFACE(1), 0, TRUE) == STATUS_IO_TIMEOUT && !Clock && !Questions,
                   "work under way is not seen");
    HOST_CHECK_MSG(AdrWaitShared(&Adapter, &Queue[2], SURFACE(0), 0, TRUE) == STATUS_IO_TIMEOUT,
                   "waiting work is not seen");
    HOST_CHECK(AdrWaitShared(&Adapter, &Queue[2], SURFACE(2), 0, TRUE) == STATUS_SUCCESS);
    HOST_CHECK(AdrWaitShared(&Adapter, &Queue[2], SURFACE(0), 1000, TRUE) == STATUS_SUCCESS);
    HOST_CHECK_MSG(Done[0] == 1 && Questions == 1, "the surface was not free yet");
    Drain();
    HOST_CHECK(AdrWaitShared(&Adapter, &Queue[2], SURFACE(0), 0, TRUE) == STATUS_SUCCESS);

    /* Work that names too many surfaces may use any of them */
    Submit(1, EVERYTHING);
    HOST_CHECK(AdrWaitShared(&Adapter, &Queue[2], SURFACE(5), 0, TRUE) == STATUS_IO_TIMEOUT);
    Drain();

    /* Work that came later is not waited for */
    Submit(1, 1);
    Stuck = TRUE;
    Clock = 0;
    HOST_CHECK(AdrWaitShared(&Adapter, &Queue[2], SURFACE(0), 50, TRUE) == STATUS_IO_TIMEOUT);
    HOST_CHECK_MSG(Clock == TICKS * 50 / 1000, "a wait took too long");
    Stuck = FALSE;
    Submit(3, 1);
    HOST_CHECK(AdrWait(&Adapter, &Queue[2], Queue[2].Submitted, 1000, TRUE) == STATUS_SUCCESS && !Done[3]);
    Close(1);
    Drain();
    HOST_CHECK(Done[3] == 1);
}

int main(void)
{
    ULONG Seed;

    for (Seed = 1; Seed <= 6; ++Seed)
        TestRandom(Seed);
    TestTurns();
    TestShared();
    TestWaits();
    TestRestart();
    TestProcessor();
    HOST_CHECK_MSG(!Allocations, "work was not freed");
    return HOST_CHECK_DONE();
}
