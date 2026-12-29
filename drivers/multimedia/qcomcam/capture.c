/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Frames of a running camera, from the interrupt to the picture
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"

/* The line only interrupts when it rises, so nothing may be left waiting */
#define CAM_MAX_EVENT_ROUNDS        8

static KSERVICE_ROUTINE CamInterrupt;
static KSTART_ROUTINE CamThread;
static KSTART_ROUTINE CamHelper;

static
LONGLONG
CamTime(VOID)
{
    LARGE_INTEGER Frequency, Counter = KeQueryPerformanceCounter(&Frequency);

    return Counter.QuadPart / Frequency.QuadPart * 10000000 + Counter.QuadPart % Frequency.QuadPart * 10000000 / Frequency.QuadPart;
}

/* The writer has gone on to the next buffer by itself, and gets another one to follow */
static
VOID
CamFrameArrived(
    _Inout_ PCAM_CAMERA Camera)
{
    ULONG Index;

    ++Camera->Frames;
    if (Camera->Ready != CAM_NO_BUFFER)
        ++Camera->Dropped;
    Camera->Ready = Camera->Current;
    Camera->ReadyTime = CamTime();
    Camera->Current = Camera->Next;
    for (Index = 0; Index == Camera->Ready || Index == Camera->Current || Index == Camera->Busy; ++Index)
        ;
    ASSERT(Index < CAM_BUFFER_COUNT);
    Camera->Next = Index;
    CamStreamNext(Camera->Unit, Camera->Buffers[Index].Physical);
}

static
BOOLEAN
NTAPI
CamInterrupt(
    _In_ PKINTERRUPT Interrupt,
    _In_ PVOID Context)
{
    PCAM_CAMERA Camera = Context;
    ULONG Events, All = 0, Round;

    UNREFERENCED_PARAMETER(Interrupt);
    for (Round = 0; Round < CAM_MAX_EVENT_ROUNDS; ++Round)
    {
        Events = CamStreamEvents(Camera->Unit);
        if (!Events)
            break;
        All |= Events;
        if (Events & CAM_EVENT_ERROR)
            ++Camera->Errors;
        if (Events & CAM_EVENT_FRAME)
            CamFrameArrived(Camera);
    }
    if (All & CAM_EVENT_FRAME)
        KeInsertQueueDpc(&Camera->Dpc, NULL, NULL);
    return TRUE;
}

VOID
NTAPI
CamFrameDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    PCAM_CAMERA Camera = Context;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    KeSetEvent(&Camera->Wake, IO_VIDEO_INCREMENT, FALSE);
}

static
VOID
CamFreeBuffers(
    _Inout_ PCAM_CAMERA Camera)
{
    ULONG Index;

    for (Index = 0; Index < CAM_BUFFER_COUNT; ++Index)
    {
        PCAM_BUFFER Buffer = &Camera->Buffers[Index];

        if (Buffer->Mdl)
            IoFreeMdl(Buffer->Mdl);
        if (Buffer->Address)
            MmFreeContiguousMemorySpecifyCache(Buffer->Address, CAM_FRAME_SIZE(Camera->Unit->Sensor), MmCached);
        RtlZeroMemory(Buffer, sizeof(*Buffer));
    }
    if (Camera->Work)
        ExFreePoolWithTag(Camera->Work, CAM_TAG);
    Camera->Work = NULL;
}

NTSTATUS
CamPrepare(
    _Inout_ PCAM_CAMERA Camera)
{
    PHYSICAL_ADDRESS Lowest = { 0 }, Highest, Boundary = { 0 };
    ULONG Index, Size = CAM_FRAME_SIZE(Camera->Unit->Sensor);

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (Camera->Work)
        return STATUS_SUCCESS;
    Highest.QuadPart = MAXULONG;
    Camera->Work = ExAllocatePoolWithTag(NonPagedPool, (CAM_HELPER_COUNT + 1) * sizeof(*Camera->Work), CAM_TAG);
    for (Index = 0; Camera->Work && Index < CAM_BUFFER_COUNT; ++Index)
    {
        PCAM_BUFFER Buffer = &Camera->Buffers[Index];

        Buffer->Address = MmAllocateContiguousMemorySpecifyCache(Size, Lowest, Highest, Boundary, MmCached);
        if (Buffer->Address)
            Buffer->Mdl = IoAllocateMdl(Buffer->Address, Size, FALSE, FALSE, NULL);
        if (!Buffer->Mdl)
            break;
        MmBuildMdlForNonPagedPool(Buffer->Mdl);
        Buffer->Physical = MmGetPhysicalAddress(Buffer->Address).LowPart;
        /* Nothing that was written there before may reach the memory later */
        KeFlushIoBuffers(Buffer->Mdl, TRUE, TRUE);
    }
    if (Camera->Work && Index == CAM_BUFFER_COUNT)
        return STATUS_SUCCESS;
    DPRINT1("qcomcam: no memory for the frames of the %s\n", Camera->Unit->Sensor->Name);
    CamFreeBuffers(Camera);
    return STATUS_INSUFFICIENT_RESOURCES;
}

VOID
CamUnprepare(
    _Inout_ PCAM_CAMERA Camera)
{
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    ASSERT(!Camera->Thread && !Camera->Unit->Streaming);
    CamFreeBuffers(Camera);
}

/* The caller holds the lock of the device */
static
NTSTATUS
CamBeginStream(
    _Inout_ PCAM_CAMERA Camera)
{
    PCAM_HARDWARE Hardware = &Camera->Device->Hardware;
    const CAM_SENSOR *Sensor = Camera->Unit->Sensor;
    NTSTATUS Status;
    KIRQL Irql;

    Irql = KeAcquireInterruptSpinLock(Camera->Interrupt);
    Camera->Current = 0;
    Camera->Next = 1;
    /* A frame that is being converted keeps its buffer, the others are free */
    if (Camera->Busy < 2)
    {
        Camera->Current = 2;
        Camera->Next = 3;
    }
    Camera->Ready = CAM_NO_BUFFER;
    KeReleaseInterruptSpinLock(Camera->Interrupt, Irql);

    Status = CamStreamStart(Hardware, Camera->Unit, Camera->Buffers[Camera->Current].Physical, Camera->Buffers[Camera->Next].Physical);
    if (NT_SUCCESS(Status))
    {
        CamSensorSetExposure(Hardware, Camera->Unit, Camera->Control.Lines,
                             Sensor->GainBase - Sensor->GainBase * CAM_GAIN_ONE / Camera->Control.SensorGain);
    }
    return Status;
}

static
VOID
CamSendExposure(
    _In_ PCAM_CAMERA Camera)
{
    const CAM_SENSOR *Sensor = Camera->Unit->Sensor;
    ULONG Lines = Camera->Control.Lines, Gain = Camera->Control.SensorGain;

    ASSERT(Gain >= CAM_GAIN_ONE);
    ExAcquireFastMutex(&Camera->Device->Lock);
    if (Camera->Unit->Streaming)
        CamSensorSetExposure(&Camera->Device->Hardware, Camera->Unit, Lines, Sensor->GainBase - Sensor->GainBase * CAM_GAIN_ONE / Gain);
    ExReleaseFastMutex(&Camera->Device->Lock);
}

static
VOID
CamSendFocus(
    _In_ PCAM_CAMERA Camera)
{
    ULONG Position;

    ExAcquireFastMutex(&Camera->FocusLock);
    Position = Camera->Order.Focus.Position;
    ExReleaseFastMutex(&Camera->FocusLock);
    ExAcquireFastMutex(&Camera->Device->Lock);
    if (Camera->LensRuns)
        CamLensMove(&Camera->Device->Hardware, Position);
    ExReleaseFastMutex(&Camera->Device->Lock);
}

static
VOID
CamRestart(
    _Inout_ PCAM_CAMERA Camera)
{
    NTSTATUS Status;

    DPRINT1("qcomcam: the %s stopped sending after %lu frames\n", Camera->Unit->Sensor->Name, Camera->Frames);
    ExAcquireFastMutex(&Camera->Device->Lock);
    CamStreamReport(Camera->Unit);
    CamStreamStop(&Camera->Device->Hardware, Camera->Unit);
    Status = CamBeginStream(Camera);
    ExReleaseFastMutex(&Camera->Device->Lock);
    Camera->Gap = TRUE;
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomcam: the %s did not start again: %lx\n", Camera->Unit->Sensor->Name, Status);
}

static
VOID
NTAPI
CamThread(
    _In_ PVOID Context)
{
    PCAM_CAMERA Camera = Context;
    LARGE_INTEGER Limit;
    NTSTATUS Status;

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    Limit.QuadPart = -10000LL * CAM_STALL_MILLISECONDS;
    for (;;)
    {
        Status = KeWaitForSingleObject(&Camera->Wake, Executive, KernelMode, FALSE, &Limit);
        if (ReadAcquire(&Camera->StopThread))
            break;
        if (Status == STATUS_TIMEOUT)
        {
            CamRestart(Camera);
            continue;
        }
        KsPinAttemptProcessing(Camera->Pin, FALSE);
        if (InterlockedExchange(&Camera->NewExposure, FALSE))
            CamSendExposure(Camera);
        if (InterlockedExchange(&Camera->NewFocus, FALSE))
            CamSendFocus(Camera);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
VOID
CamDrawStrips(
    _In_ PCAM_CAMERA Camera,
    _Inout_ PCAM_WORK Work)
{
    ULONG Strip, Count = CamStripCount(Camera->Mode);

    while ((Strip = InterlockedIncrement(&Camera->NextStrip) - 1) < Count)
        CamConvertStrip(Work, &Camera->Tone, &Camera->Raw, Camera->Mode, Strip, Camera->Picture);
}

static
VOID
NTAPI
CamHelper(
    _In_ PVOID Context)
{
    PCAM_CAMERA Camera = Context;
    PCAM_WORK Work = &Camera->Work[InterlockedIncrement(&Camera->HelperNumber) - 1];

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    for (;;)
    {
        KeWaitForSingleObject(&Camera->Job, Executive, KernelMode, FALSE, NULL);
        if (ReadAcquire(&Camera->StopHelpers))
            break;
        CamDrawStrips(Camera, Work);
        if (InterlockedDecrement(&Camera->Pending) == 0)
            KeSetEvent(&Camera->JobDone, IO_NO_INCREMENT, FALSE);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
NTSTATUS
CamStartThread(
    _Inout_ PCAM_CAMERA Camera,
    _In_ PKSTART_ROUTINE Routine,
    _Out_ PKTHREAD *Thread)
{
    OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;
    HANDLE Handle;

    *Thread = NULL;
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Handle, THREAD_ALL_ACCESS, &Attributes, NULL, NULL, Routine, Camera);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ObReferenceObjectByHandle(Handle, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)Thread, NULL);
    ASSERT(NT_SUCCESS(Status));
    ZwClose(Handle);
    return Status;
}

static
VOID
CamEndThread(
    _Inout_ PKTHREAD *Thread)
{
    if (!*Thread)
        return;
    KeWaitForSingleObject(*Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(*Thread);
    *Thread = NULL;
}

static
NTSTATUS
CamStartHelpers(
    _Inout_ PCAM_CAMERA Camera)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    ASSERT(KeReadStateSemaphore(&Camera->Job) == 0);
    Camera->StopHelpers = FALSE;
    Camera->HelperNumber = 0;
    for (Index = 0; NT_SUCCESS(Status) && Index < CAM_HELPER_COUNT; ++Index)
        Status = CamStartThread(Camera, CamHelper, &Camera->Helpers[Index]);
    return Status;
}

static
VOID
CamStopHelpers(
    _Inout_ PCAM_CAMERA Camera)
{
    ULONG Index;

    WriteRelease(&Camera->StopHelpers, TRUE);
    KeReleaseSemaphore(&Camera->Job, IO_NO_INCREMENT, CAM_HELPER_COUNT, FALSE);
    for (Index = 0; Index < CAM_HELPER_COUNT; ++Index)
        CamEndThread(&Camera->Helpers[Index]);
    KeInitializeSemaphore(&Camera->Job, 0, MAXLONG);
}

NTSTATUS
CamStart(
    _Inout_ PCAM_CAMERA Camera)
{
    PCAM_HARDWARE Hardware = &Camera->Device->Hardware;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Line = &Camera->Line;
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    ASSERT(Camera->Work && Camera->Mode && !Camera->Interrupt);
    Camera->Frames = Camera->Dropped = Camera->Errors = Camera->Delivered = 0;
    Camera->Gap = FALSE;
    Camera->NewExposure = FALSE;
    Camera->Busy = Camera->Ready = CAM_NO_BUFFER;
    CamControlStart(&Camera->Control, Camera->Unit->Sensor->FrameLines - 10,
                    Camera->Unit->Sensor->GainBase * CAM_GAIN_ONE / (Camera->Unit->Sensor->GainBase - Camera->Unit->Sensor->GainLimit));
    CamSetTone(&Camera->Tone, &Camera->Control);

    ExAcquireFastMutex(&Camera->Device->Lock);
    Status = CamUnitPowerUp(Hardware, Camera->Unit);
    ExReleaseFastMutex(&Camera->Device->Lock);
    if (!NT_SUCCESS(Status))
        return Status;
    Camera->StopThread = FALSE;
    KeClearEvent(&Camera->Wake);
    /* The writer is quiet until the stream starts */
    Status = IoConnectInterrupt(&Camera->Interrupt, CamInterrupt, Camera, NULL, Line->u.Interrupt.Vector, (KIRQL)Line->u.Interrupt.Level,
                                (KIRQL)Line->u.Interrupt.Level, (Line->Flags & CM_RESOURCE_INTERRUPT_LATCHED) ? Latched : LevelSensitive,
                                FALSE, Line->u.Interrupt.Affinity, FALSE);
    if (NT_SUCCESS(Status))
    {
        ExAcquireFastMutex(&Camera->Device->Lock);
        Status = CamBeginStream(Camera);
        if (NT_SUCCESS(Status))
            CamStartFocus(Camera, Camera->HasLens && NT_SUCCESS(CamLensStart(Hardware)));
        ExReleaseFastMutex(&Camera->Device->Lock);
    }
    if (NT_SUCCESS(Status))
        Status = CamStartHelpers(Camera);
    if (NT_SUCCESS(Status))
        Status = CamStartThread(Camera, CamThread, &Camera->Thread);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomcam: the %s did not start: %lx\n", Camera->Unit->Sensor->Name, Status);
        CamStop(Camera);
    }
    return Status;
}

VOID
CamStop(
    _Inout_ PCAM_CAMERA Camera)
{
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (Camera->Thread)
    {
        WriteRelease(&Camera->StopThread, TRUE);
        KeSetEvent(&Camera->Wake, IO_NO_INCREMENT, FALSE);
        CamEndThread(&Camera->Thread);
        DPRINT1("qcomcam: %s: %lu frames, %lu delivered, %lu dropped, %lu errors\n", Camera->Unit->Sensor->Name,
                Camera->Frames, Camera->Delivered, Camera->Dropped, Camera->Errors);
    }
    CamStopHelpers(Camera);
    ExAcquireFastMutex(&Camera->Device->Lock);
    CamStopFocus(Camera);
    CamStreamStop(&Camera->Device->Hardware, Camera->Unit);
    CamUnitPowerDown(&Camera->Device->Hardware, Camera->Unit);
    ExReleaseFastMutex(&Camera->Device->Lock);
    if (Camera->Interrupt)
        IoDisconnectInterrupt(Camera->Interrupt);
    Camera->Interrupt = NULL;
    KeFlushQueuedDpcs();
    Camera->Ready = CAM_NO_BUFFER;
}

/* The buffer stays with the caller until CamReturnFrame */
ULONG
CamTakeFrame(
    _Inout_ PCAM_CAMERA Camera,
    _Out_ PLONGLONG Time)
{
    ULONG Buffer;
    KIRQL Irql;

    *Time = 0;
    Irql = KeAcquireInterruptSpinLock(Camera->Interrupt);
    ASSERT(Camera->Busy == CAM_NO_BUFFER);
    Buffer = Camera->Ready;
    if (Buffer != CAM_NO_BUFFER)
    {
        *Time = Camera->ReadyTime;
        Camera->Busy = Buffer;
        Camera->Ready = CAM_NO_BUFFER;
    }
    KeReleaseInterruptSpinLock(Camera->Interrupt, Irql);
    return Buffer;
}

VOID
CamReturnFrame(
    _Inout_ PCAM_CAMERA Camera)
{
    KIRQL Irql;

    Irql = KeAcquireInterruptSpinLock(Camera->Interrupt);
    ASSERT(Camera->Busy < CAM_BUFFER_COUNT);
    Camera->Busy = CAM_NO_BUFFER;
    KeReleaseInterruptSpinLock(Camera->Interrupt, Irql);
}

VOID
CamDrawFrame(
    _Inout_ PCAM_CAMERA Camera,
    _In_ ULONG Buffer,
    _Out_ PUCHAR Picture)
{
    const CAM_SENSOR *Sensor = Camera->Unit->Sensor;
    CAM_STATISTICS Statistics;
    PCAM_RAW Raw = &Camera->Raw;

    ASSERT(Buffer < CAM_BUFFER_COUNT && Camera->Busy == Buffer);
    KeFlushIoBuffers(Camera->Buffers[Buffer].Mdl, TRUE, TRUE);
    Raw->Data = Camera->Buffers[Buffer].Address;
    Raw->LineSize = CAM_LINE_SIZE(Sensor);
    Raw->Width = Sensor->Width;
    Raw->Height = Sensor->Height;
    Raw->TurnRight = Camera->Unit->Index == CAM_FRONT;
    if (Camera->Delivered % CAM_CONTROL_FRAMES == CAM_CONTROL_FRAMES - 1)
    {
        CamMeasure(Raw, &Statistics);
        if (CamControlStep(&Camera->Control, &Statistics))
        {
            InterlockedExchange(&Camera->NewExposure, TRUE);
            KeSetEvent(&Camera->Wake, IO_NO_INCREMENT, FALSE);
        }
        CamSetTone(&Camera->Tone, &Camera->Control);
    }
    CamFollowFocus(Camera);

    ASSERT(Camera->Pending == 0);
    Camera->Picture = Picture;
    Camera->NextStrip = 0;
    Camera->Pending = CAM_HELPER_COUNT;
    KeReleaseSemaphore(&Camera->Job, IO_NO_INCREMENT, CAM_HELPER_COUNT, FALSE);
    CamDrawStrips(Camera, &Camera->Work[CAM_HELPER_COUNT]);
    KeWaitForSingleObject(&Camera->JobDone, Executive, KernelMode, FALSE, NULL);
    ++Camera->Delivered;
}
