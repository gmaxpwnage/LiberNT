/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The microphone is only muted during a call, next to other requests, and a new call starts with it on
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "sdk/lib/drivers/csq/csq.c"
#include "drivers/bus/qcmodem/cellio.c"
#include <hostrt.h>

static QCM_DEVICE *Device;
static QCM_LINK *Audio;
static NTSTATUS MuteStatus;

NTSTATUS QcmSoundMute(PQCM_LINK Link, BOOLEAN Muted)
{
    HOST_CHECK(Link == Audio);
    if (NT_SUCCESS(MuteStatus))
        Link->Sound.Muted = Muted;
    return MuteStatus;
}

/* Its answer comes later than this test lasts */
NTSTATUS QcmCellEnd(PQCM_LINK Link, UCHAR Call)
{
    (void)Link, (void)Call;
    return STATUS_SUCCESS;
}

static NTSTATUS Ask(ULONG Kind, ULONG Call, PULONG Number)
{
    CELLRADIO_REQUEST Request = { Kind, Call };

    return QcmCellTakeRequest(Device, &Request, Number);
}

/* Returns the error the program sees */
static ULONG Mute(BOOLEAN Muted)
{
    ULONG Number;

    HOST_CHECK(Ask(CellRadioMute, Muted, &Number) == STATUS_SUCCESS && Number);
    QcmCellHandleClients(Device);
    HOST_CHECK(Device->CellStatus.RequestDone[CELLRADIO_CLASS_SOUND] == Number);
    return Device->CellStatus.RequestError[CELLRADIO_CLASS_SOUND];
}

static VOID SetCall(ULONG Index, UCHAR State)
{
    Device->Link.Cell.Status.Calls[Index].State = State;
}

int main(void)
{
    ULONG Number, Seen;

    Device = calloc(1, sizeof(*Device));
    Audio = calloc(1, sizeof(*Audio));
    QcmCellInitialize(Device);
    Device->Link.Owner = Device;

    /* No sound, then no call */
    SetCall(0, CELLRADIO_CALL_ACTIVE);
    HOST_CHECK(Mute(TRUE) == QCM_ERROR_NOT_SENT && !Device->CellStatus.Muted);
    Device->Audio = Audio;
    SetCall(0, CELLRADIO_CALL_NONE);
    HOST_CHECK(Mute(TRUE) == QCM_ERROR_NOT_SENT && !Device->CellStatus.Muted && !Audio->Sound.Muted);

    SetCall(0, CELLRADIO_CALL_ALERTING);
    Seen = Device->StateNumber;
    HOST_CHECK(!Mute(TRUE) && Device->CellStatus.Muted && Audio->Sound.Muted && Device->StateNumber != Seen);
    HOST_CHECK(!Mute(FALSE) && !Device->CellStatus.Muted && !Audio->Sound.Muted);

    /* The status tells what the microphone does, not what was asked for */
    MuteStatus = STATUS_IO_DEVICE_ERROR;
    HOST_CHECK(Mute(TRUE) == QCM_ERROR_NOT_SENT && !Device->CellStatus.Muted);
    MuteStatus = STATUS_SUCCESS;

    /* The modem has not yet answered another request */
    HOST_CHECK(Ask(CellRadioEnd, 1, &Number) == STATUS_SUCCESS);
    QcmCellHandleClients(Device);
    HOST_CHECK(Ask(CellRadioEnd, 1, &Number) == STATUS_DEVICE_BUSY);
    HOST_CHECK(!Mute(TRUE) && Device->CellStatus.Muted);

    /* One of two calls ends, then the other */
    SetCall(1, CELLRADIO_CALL_HELD);
    SetCall(0, CELLRADIO_CALL_NONE);
    HOST_CHECK(QcmCellFollowCalls(Device) && Device->CellStatus.Muted && Audio->Sound.Muted);
    SetCall(1, CELLRADIO_CALL_NONE);
    Seen = Device->StateNumber;
    HOST_CHECK(!QcmCellFollowCalls(Device) && !Device->CellStatus.Muted && !Audio->Sound.Muted && Device->StateNumber != Seen);
    Seen = Device->StateNumber;
    HOST_CHECK(!QcmCellFollowCalls(Device) && Device->StateNumber == Seen);

    HOST_CHECK(Ask(CellRadioMute + 1, 0, &Number) == STATUS_INVALID_PARAMETER);
    free(Audio);
    free(Device);
    return HOST_CHECK_DONE();
}
