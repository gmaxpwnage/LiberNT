/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The thread that owns the link to the modem, and what the Wi-Fi driver sees of it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#define QCM_SERVICE_NOTIFIER        66
#define QCM_SERVICE_WIFI            69
#define QCM_MODEM_INSTANCE          180
#define QCM_OPEN_ATTEMPTS           2000
#define QCM_IDLE_MILLISECONDS       100
#define QCM_SECURE_INTERRUPTED      1

VOID
QcmRingDoorbell(
    _In_ PQCM_LINK Link,
    _In_ ULONG Bits)
{
    WRITE_REGISTER_ULONG((PULONG)Link->Doorbell, Bits);
}

LONG64
QcmSecureCall(
    _In_ ULONG64 Function,
    _In_ ULONG64 Description,
    _In_reads_(5) const ULONG64 *Arguments)
{
    register ULONG64 x0 __asm__("x0") = Function;
    register ULONG64 x1 __asm__("x1");
    register ULONG64 x2 __asm__("x2");
    register ULONG64 x3 __asm__("x3");
    register ULONG64 x4 __asm__("x4");
    register ULONG64 x5 __asm__("x5");
    register ULONG64 x6 __asm__("x6") = Arguments[4];
    register ULONG64 x7 __asm__("x7");

    __dsb(_ARM64_BARRIER_SY);
    /* The secure firmware gives the processor back for interrupts: x6 names the call to resume */
    do
    {
        x1 = Description;
        x2 = Arguments[0];
        x3 = Arguments[1];
        x4 = Arguments[2];
        x5 = Arguments[3];
        x7 = 0;
        __asm__ __volatile__(
            "smc #0"
            : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
            :
            : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    } while (x0 == QCM_SECURE_INTERRUPTED);
    return x0 ? (LONG64)x0 : (LONG64)x1;
}

static
VOID
QcmLockClient(
    _In_ PQCM_DEVICE Device)
{
    KeWaitForSingleObject(&Device->ClientLock, Executive, KernelMode, FALSE, NULL);
}

static
VOID
QcmUnlockClient(
    _In_ PQCM_DEVICE Device)
{
    KeReleaseMutex(&Device->ClientLock, FALSE);
}

static
VOID
QcmNotifyClient(
    _In_ PQCM_DEVICE Device)
{
    QCM_WIFI_STATE State = Device->Link.WifiState;

    QcmLockClient(Device);
    Device->ClientIsNew = FALSE;
    if (Device->ClientRoutine)
    {
        if (Device->Failed || State == QcmWifiFailed)
            Device->ClientRoutine(Device->ClientContext, QcwlanFirmwareGone);
        else if (State == QcmWifiReady)
            Device->ClientRoutine(Device->ClientContext, QcwlanFirmwareReady);
        else if (State == QcmWifiRunning)
            Device->ClientRoutine(Device->ClientContext, QcwlanFirmwareRunning);
    }
    QcmUnlockClient(Device);
}

VOID
QcmWifiChanged(
    _Inout_ PQCM_LINK Link)
{
    DPRINT("qcmodem: Wi-Fi firmware state %d\n", Link->WifiState);
    QcmNotifyClient(Link->Owner);
}

VOID
QcmServiceArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Service,
    _In_ ULONG Instance,
    _In_ ULONG Port)
{
    if (Service == QCM_SERVICE_NOTIFIER && (Instance >> 8) == QCM_MODEM_INSTANCE)
        QcmNotifierArrived(Link, Port);
    if (Service == QCM_SERVICE_WIFI)
        QcmWifiArrived(Link, Port);
}

VOID
QcmModemFailed(
    _Inout_ PQCM_LINK Link,
    _In_z_ PCSTR Reason)
{
    PQCM_DEVICE Device = Link->Owner;

    DPRINT1("qcmodem: the modem stopped: %s\n", Reason);
    Device->Failed = TRUE;
}

static
VOID
QcmHandleClient(
    _Inout_ PQCM_DEVICE Device)
{
    const QCWLAN_SETUP *Setup;
    BOOLEAN IsNew, Disables;

    QcmLockClient(Device);
    IsNew = Device->ClientIsNew;
    Disables = Device->ClientDisables;
    Setup = Device->ClientSetup;
    Device->ClientDisables = FALSE;
    Device->ClientSetup = NULL;
    QcmUnlockClient(Device);

    if (IsNew)
        QcmNotifyClient(Device);
    if (Disables)
        QcmWifiDisable(&Device->Link);
    if (Setup && !NT_SUCCESS(QcmWifiEnable(&Device->Link, Setup)))
        DPRINT1("qcmodem: the pipes of the Wi-Fi firmware did not start\n");
}

static
NTSTATUS
QcmOpen(
    _Inout_ PQCM_DEVICE Device)
{
    NTSTATUS Status;
    LARGE_INTEGER Pause;
    ULONG Attempt;

    Status = QcmReadStorage(Device);
    if (NT_SUCCESS(Status))
        Status = QcmModemStart(&Device->Link);
    QcmUnmapFirmware(&Device->Link);
    if (!NT_SUCCESS(Status))
        return Status;
    Pause.QuadPart = -10000;
    for (Attempt = 0; Attempt < QCM_OPEN_ATTEMPTS && !Device->Stopping; ++Attempt)
    {
        Status = QcmLinkOpen(&Device->Link);
        if (Status != STATUS_DEVICE_NOT_READY)
            break;
        KeDelayExecutionThread(KernelMode, FALSE, &Pause);
    }
    return Status;
}

/* Returns TRUE if there may be more to do */
static
BOOLEAN
QcmPollAudio(
    _Inout_ PQCM_DEVICE Device,
    _In_ ULONG Milliseconds)
{
    PQCM_LINK Link = Device->Audio;
    BOOLEAN Call = FALSE, More;
    NTSTATUS Status;
    ULONG Index;

    if (!Link)
        return FALSE;
    if (!Device->AudioOpen)
    {
        Status = QcmLinkOpen(Link);
        if (Status == STATUS_DEVICE_NOT_READY)
            return FALSE;
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("qcmodem: no link to the audio processor: %lx\n", Status);
            QcmUnmapAudio(Device);
            return FALSE;
        }
        Device->AudioOpen = TRUE;
    }
    More = QcmLinkPoll(Link);
    for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
        Call |= Device->Link.Cell.Status.Calls[Index].State != 0;
    Link->Playback.Wanted = Device->SoundOn;
    QcmAudioPoll(Link, Call, Milliseconds);
    QcmPollSensors(Device, Milliseconds);
    /* What that asked for should not wait until something else happens */
    if (Link->Channels[QCM_CHANNEL_AUDIO].FirstPacket || Link->Channels[QCM_CHANNEL_ROUTER].FirstPacket ||
        Link->Channels[QCM_CHANNEL_RPC].FirstPacket)
    {
        More |= QcmLinkPoll(Link);
    }
    Device->AudioReady = Link->Channels[QCM_CHANNEL_AUDIO].Remote != 0;
    return More;
}

static
VOID
NTAPI
QcmThread(
    _In_ PVOID Context)
{
    PQCM_DEVICE Device = Context;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;
    BOOLEAN More;
    ULONG Now;

    Status = QcmOpen(Device);
    DPRINT1("qcmodem: start finished with %lx\n", Status);
    if (NT_SUCCESS(Status) && !NT_SUCCESS(QcmStartAudio(Device)))
        DPRINT1("qcmodem: no calls and no sound, the audio processor does not start\n");
    if (NT_SUCCESS(Status))
        QcmConnectInterrupts(Device);
    else
        Device->Failed = TRUE;

    /* All packets of the cellular network pass this thread */
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    Timeout.QuadPart = -10000LL * QCM_IDLE_MILLISECONDS;
    while (!Device->Stopping && !Device->Failed)
    {
        QcmHandleClient(Device);
        QcmCellHandleClients(Device);
        Now = (ULONG)(KeQueryInterruptTime() / 10000);
        QcmCellPoll(&Device->Link, Now);
        More = QcmLinkPoll(&Device->Link);
        More |= QcmPollAudio(Device, Now);
        if (!QcmCellPollPackets(Device) && !More)
            KeWaitForSingleObject(&Device->WorkEvent, Executive, KernelMode, FALSE, &Timeout);
    }

    QcmDisconnectInterrupts(Device);
    QcmLinkClose(&Device->Link);
    if (Device->Audio)
    {
        /* TODO: keep the sound when only the modem has failed */
        QcmPlaybackAbandon(Device->Audio);
        QcmLinkClose(Device->Audio);
        QcmUnmapAudio(Device);
    }
    Device->NetworkIsNew = TRUE;
    while (!Device->Stopping)
    {
        QcmNotifyClient(Device);
        QcmCellHandleClients(Device);
        KeWaitForSingleObject(&Device->WorkEvent, Executive, KernelMode, FALSE, NULL);
    }
    PsTerminateSystemThread(Status);
}

static
VOID
NTAPI
QcmDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    PQCM_DEVICE Device = Context;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    KeSetEvent(&Device->WorkEvent, IO_NETWORK_INCREMENT, FALSE);
}

NTSTATUS
QcmStartThread(
    _Inout_ PQCM_DEVICE Device)
{
    NTSTATUS Status;
    HANDLE Thread;

    ASSERT(!Device->Thread);
    Device->Stopping = FALSE;
    Device->Failed = FALSE;
    Device->Link.Owner = Device;
    KeInitializeDpc(&Device->Dpc, QcmDpc, Device);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, QcmThread, Device);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&Device->Thread, NULL);
    ASSERT(NT_SUCCESS(Status));
    ZwClose(Thread);
    return Status;
}

VOID
QcmStopThread(
    _Inout_ PQCM_DEVICE Device)
{
    if (!Device->Thread)
        return;
    Device->Stopping = TRUE;
    KeSetEvent(&Device->WorkEvent, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(Device->Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Device->Thread);
}

VOID
NTAPI
QcmReference(
    _In_ PVOID Context)
{
    PQCM_DEVICE Device = Context;

    ObReferenceObject(Device->Self);
}

VOID
NTAPI
QcmDereference(
    _In_ PVOID Context)
{
    PQCM_DEVICE Device = Context;

    ObDereferenceObject(Device->Self);
}

static
NTSTATUS
NTAPI
QcmAttach(
    _In_ PVOID Context,
    _In_ PQCWLAN_EVENT_ROUTINE Routine,
    _In_ PVOID RoutineContext)
{
    PQCM_DEVICE Device = Context;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();
    QcmLockClient(Device);
    if (Device->ClientRoutine)
    {
        Status = STATUS_DEVICE_BUSY;
    }
    else
    {
        Device->ClientRoutine = Routine;
        Device->ClientContext = RoutineContext;
        Device->ClientIsNew = TRUE;
    }
    QcmUnlockClient(Device);
    KeSetEvent(&Device->WorkEvent, IO_NO_INCREMENT, FALSE);
    return Status;
}

static
VOID
NTAPI
QcmDetach(
    _In_ PVOID Context)
{
    PQCM_DEVICE Device = Context;

    PAGED_CODE();
    QcmLockClient(Device);
    Device->ClientRoutine = NULL;
    Device->ClientContext = NULL;
    Device->ClientSetup = NULL;
    Device->ClientDisables = TRUE;
    QcmUnlockClient(Device);
    KeSetEvent(&Device->WorkEvent, IO_NO_INCREMENT, FALSE);
}

static
NTSTATUS
NTAPI
QcmEnable(
    _In_ PVOID Context,
    _In_ const QCWLAN_SETUP *Setup)
{
    PQCM_DEVICE Device = Context;

    PAGED_CODE();
    if (Device->Failed)
        return STATUS_DEVICE_NOT_READY;
    QcmLockClient(Device);
    Device->ClientSetup = Setup;
    QcmUnlockClient(Device);
    KeSetEvent(&Device->WorkEvent, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
QcmDisable(
    _In_ PVOID Context)
{
    PQCM_DEVICE Device = Context;

    PAGED_CODE();
    QcmLockClient(Device);
    Device->ClientSetup = NULL;
    Device->ClientDisables = TRUE;
    QcmUnlockClient(Device);
    KeSetEvent(&Device->WorkEvent, IO_NO_INCREMENT, FALSE);
}

VOID
QcmFillInterface(
    _In_ PQCM_DEVICE Device,
    _Out_ PQCWLAN_FIRMWARE_INTERFACE Interface)
{
    Interface->Size = sizeof(*Interface);
    Interface->Version = QCWLAN_FIRMWARE_VERSION;
    Interface->Context = Device;
    Interface->InterfaceReference = QcmReference;
    Interface->InterfaceDereference = QcmDereference;
    Interface->Attach = QcmAttach;
    Interface->Detach = QcmDetach;
    Interface->Enable = QcmEnable;
    Interface->Disable = QcmDisable;
    QcmReference(Device);
}
