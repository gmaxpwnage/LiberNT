/*
 * PROJECT:     LiberNT Qualcomm Flash Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests of flashlight programs, and the camera's precedence over them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomflash.h"

VOID
FlashInitialize(
    _Out_ PFLASH_STATE State)
{
    RtlZeroMemory(State, sizeof(*State));
    ExInitializeFastMutex(&State->Lock);
    State->Percent = QCOM_FLASH_DEFAULT_PERCENT;
}

/* The caller holds the lock. An LED that did not go out before gets another try. */
static
VOID
FlashDarken(
    _Inout_ PFLASH_STATE State)
{
    if (State->Led.Lit)
        FlashLedOff(&State->Led);
    State->Emitting = FALSE;
}

NTSTATUS
FlashPowerUp(
    _Inout_ PFLASH_STATE State)
{
    NTSTATUS Status;

    ExAcquireFastMutex(&State->Lock);
    ASSERT(!State->Emitting);
    Status = FlashLedPrepare(&State->Led);
    ExReleaseFastMutex(&State->Lock);
    return Status;
}

VOID
FlashPowerDown(
    _Inout_ PFLASH_STATE State)
{
    ExAcquireFastMutex(&State->Lock);
    FlashDarken(State);
    ExReleaseFastMutex(&State->Lock);
}

NTSTATUS
FlashOpenLamp(
    _Inout_ PFLASH_STATE State,
    _In_ PVOID File)
{
    NTSTATUS Status = STATUS_SUCCESS;

    ExAcquireFastMutex(&State->Lock);
    /* What the system answers for any device that takes one user at a time */
    if (State->Lamp)
        Status = STATUS_ACCESS_DENIED;
    else
        State->Lamp = File;
    ExReleaseFastMutex(&State->Lock);
    return Status;
}

VOID
FlashCloseLamp(
    _Inout_ PFLASH_STATE State,
    _In_ PVOID File)
{
    ExAcquireFastMutex(&State->Lock);
    if (State->Lamp == File)
    {
        if (!State->Camera)
            FlashDarken(State);
        ASSERT(!State->Emitting);
        State->Lamp = NULL;
        State->Percent = QCOM_FLASH_DEFAULT_PERCENT;
    }
    ExReleaseFastMutex(&State->Lock);
}

NTSTATUS
FlashOpenCamera(
    _Inout_ PFLASH_STATE State,
    _In_ PVOID File)
{
    NTSTATUS Status = STATUS_SUCCESS;

    ExAcquireFastMutex(&State->Lock);
    if (State->Camera)
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else
    {
        FlashDarken(State);
        State->Camera = File;
        FlashNotify(State, &GUID_LAMP_RESOURCES_LOST);
    }
    ExReleaseFastMutex(&State->Lock);
    return Status;
}

VOID
FlashCloseCamera(
    _Inout_ PFLASH_STATE State,
    _In_ PVOID File)
{
    ExAcquireFastMutex(&State->Lock);
    if (State->Camera == File)
    {
        FlashDarken(State);
        State->Camera = NULL;
        FlashNotify(State, &GUID_LAMP_RESOURCES_AVAILABLE);
    }
    ExReleaseFastMutex(&State->Lock);
}

NTSTATUS
FlashSetTorch(
    _Inout_ PFLASH_STATE State,
    _In_ PVOID File,
    _In_ const QCOM_FLASH_TORCH *Torch)
{
    NTSTATUS Status;

    if (Torch->Percent > 100)
        return STATUS_INVALID_PARAMETER;
    ExAcquireFastMutex(&State->Lock);
    if (State->Camera != File)
        Status = STATUS_ACCESS_DENIED;
    else
        Status = Torch->On ? FlashLedOn(&State->Led, Torch->Percent) : FlashLedOff(&State->Led);
    ExReleaseFastMutex(&State->Lock);
    return Status;
}

static
NTSTATUS
FlashReply(
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ size_t Length,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size,
    _Out_ PULONG_PTR Information)
{
    if (Length < Size)
        return STATUS_BUFFER_TOO_SMALL;
    RtlCopyMemory(Buffer, Data, Size);
    *Information = Size;
    return STATUS_SUCCESS;
}

/* The caller holds the lock */
static
NTSTATUS
FlashEmit(
    _Inout_ PFLASH_STATE State,
    _In_ BOOLEAN Emit,
    _In_ UCHAR Percent)
{
    NTSTATUS Status;

    ASSERT(!State->Camera);
    /* No light at zero percent, which is less than the LED's lowest */
    Status = Emit && Percent ? FlashLedOn(&State->Led, Percent) : FlashLedOff(&State->Led);
    if (NT_SUCCESS(Status))
        State->Percent = Percent;
    State->Emitting = NT_SUCCESS(Status) ? Emit : State->Led.Lit;
    return Status;
}

static
NTSTATUS
FlashLampSet(
    _Inout_ PFLASH_STATE State,
    _In_ ULONG Code,
    _In_ const VOID *Buffer,
    _In_ size_t Length)
{
    const LAMP_INTENSITY_WHITE *White = Buffer;
    LAMP_MODE Mode;

    switch (Code)
    {
        case IOCTL_LAMP_SET_MODE:
            if (Length < sizeof(Mode))
                return STATUS_BUFFER_TOO_SMALL;
            Mode = *(const LAMP_MODE *)Buffer;
            if (Mode == LAMP_MODE_WHITE)
                return STATUS_SUCCESS;
            return Mode == LAMP_MODE_COLOR ? STATUS_NOT_SUPPORTED : STATUS_INVALID_PARAMETER;

        case IOCTL_LAMP_SET_INTENSITY_WHITE:
            if (Length < sizeof(*White))
                return STATUS_BUFFER_TOO_SMALL;
            if (White->Value > 100)
                return STATUS_INVALID_PARAMETER;
            if (State->Emitting)
                return FlashEmit(State, TRUE, White->Value);
            State->Percent = White->Value;
            return STATUS_SUCCESS;

        case IOCTL_LAMP_SET_EMITTING_LIGHT:
            if (Length < sizeof(BOOLEAN))
                return STATUS_BUFFER_TOO_SMALL;
            return FlashEmit(State, *(const BOOLEAN *)Buffer != FALSE, State->Percent);

        default:
            ASSERT(Code == IOCTL_LAMP_SET_INTENSITY_COLOR);
            return STATUS_NOT_SUPPORTED;
    }
}

static
NTSTATUS
FlashLampGet(
    _In_ const FLASH_STATE *State,
    _In_ ULONG Code,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ size_t Length,
    _Out_ PULONG_PTR Information)
{
    LAMP_INTENSITY_WHITE White = { State->Percent };
    LAMP_MODE Mode = LAMP_MODE_WHITE;
    ULONG Emitting = State->Emitting;

    switch (Code)
    {
        case IOCTL_LAMP_GET_MODE:
            return FlashReply(Buffer, Length, &Mode, sizeof(Mode), Information);

        case IOCTL_LAMP_GET_INTENSITY_WHITE:
            return FlashReply(Buffer, Length, &White, sizeof(White), Information);

        case IOCTL_LAMP_GET_EMITTING_LIGHT:
            /* The documentation has a BOOLEAN in the buffer and the size of a DWORD in the answer */
            return FlashReply(Buffer, Length, &Emitting, Length < sizeof(Emitting) ? sizeof(BOOLEAN) : sizeof(Emitting), Information);

        default:
            ASSERT(Code == IOCTL_LAMP_GET_INTENSITY_COLOR);
            return STATUS_NOT_SUPPORTED;
    }
}

NTSTATUS
FlashLampControl(
    _Inout_ PFLASH_STATE State,
    _In_ PVOID File,
    _In_ ULONG Code,
    _Inout_opt_ PVOID Buffer,
    _In_ size_t InputLength,
    _In_ size_t OutputLength,
    _Out_ PULONG_PTR Information)
{
    static const LAMP_CAPABILITIES_WHITE White = { TRUE };
    static const LAMP_CAPABILITIES_COLOR Color = { FALSE, FALSE };
    BOOLEAN Set = FALSE;
    NTSTATUS Status;

    *Information = 0;
    switch (Code)
    {
        case IOCTL_LAMP_GET_CAPABILITIES_WHITE:
            return FlashReply(Buffer, OutputLength, &White, sizeof(White), Information);

        case IOCTL_LAMP_GET_CAPABILITIES_COLOR:
            return FlashReply(Buffer, OutputLength, &Color, sizeof(Color), Information);

        case IOCTL_LAMP_SET_MODE:
        case IOCTL_LAMP_SET_INTENSITY_WHITE:
        case IOCTL_LAMP_SET_INTENSITY_COLOR:
        case IOCTL_LAMP_SET_EMITTING_LIGHT:
            Set = TRUE;
            break;

        case IOCTL_LAMP_GET_MODE:
        case IOCTL_LAMP_GET_INTENSITY_WHITE:
        case IOCTL_LAMP_GET_INTENSITY_COLOR:
        case IOCTL_LAMP_GET_EMITTING_LIGHT:
            break;

        default:
            return STATUS_INVALID_DEVICE_REQUEST;
    }

    ExAcquireFastMutex(&State->Lock);
    if (State->Lamp != File)
        Status = STATUS_ACCESS_DENIED;
    else if (State->Camera)
        Status = STATUS_RESOURCE_IN_USE;
    else if (Set)
        Status = FlashLampSet(State, Code, Buffer, InputLength);
    else
        Status = FlashLampGet(State, Code, Buffer, OutputLength, Information);
    ExReleaseFastMutex(&State->Lock);
    return Status;
}
