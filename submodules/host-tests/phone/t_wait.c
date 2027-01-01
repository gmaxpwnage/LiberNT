/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A program that waits for news of the cellular radio misses none, and its request can be canceled
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "sdk/lib/drivers/csq/csq.c"
#include "drivers/bus/qcmodem/cellio.c"
#include <hostrt.h>

static QCM_DEVICE *Device;
static FILE_OBJECT Files[2];
static ULONG Completed;

/* A program is only told about the end of its request if the request was marked before it ended */
static BOOLEAN IsMarked(PIRP Irp)
{
    return (IoGetCurrentIrpStackLocation(Irp)->Control & SL_PENDING_RETURNED) != 0;
}

/* What the function left on its stack does not matter to a request that waits */
static NTSTATUS Wait(PIRP Irp, PULONG Buffer, ULONG File)
{
    PIO_STACK_LOCATION Stack;
    NTSTATUS Status;

    Irp->StackCount = Irp->CurrentLocation = 1;
    Stack = Irp->Tail.Overlay.CurrentStackLocation = (PIO_STACK_LOCATION)(Irp + 1);
    Stack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
    Stack->Control = 0;
    Stack->FileObject = &Files[File];
    Stack->Parameters.DeviceIoControl.IoControlCode = IOCTL_CELLRADIO_WAIT;
    Stack->Parameters.DeviceIoControl.InputBufferLength = Stack->Parameters.DeviceIoControl.OutputBufferLength = sizeof(ULONG);
    Irp->AssociatedIrp.SystemBuffer = Buffer;
    Irp->IoStatus.Status = STATUS_PENDING;
    Status = QcmCellControl(Device, Irp);
    HOST_CHECK(IsMarked(Irp) == (Status == STATUS_PENDING));
    return Status;
}

VOID FASTCALL IofCompleteRequest(PIRP Irp, CCHAR Boost)
{
    (void)Boost;
    HOST_CHECK(Irp->IoStatus.Status != STATUS_PENDING);
    HOST_CHECK(IsMarked(Irp));
    ++Completed;
}

int main(void)
{
    ULONG Buffers[3] = { 0 }, Index;
    PIRP Irps[3];

    Device = calloc(1, sizeof(*Device));
    for (Index = 0; Index < 3; ++Index)
        Irps[Index] = calloc(1, sizeof(IRP) + sizeof(IO_STACK_LOCATION));
    QcmCellInitialize(Device);

    /* The first answer comes at once */
    HOST_CHECK(Wait(Irps[0], &Buffers[0], 0) == STATUS_PENDING && Completed == 1);
    HOST_CHECK(Irps[0]->IoStatus.Status == STATUS_SUCCESS && Irps[0]->IoStatus.Information == sizeof(ULONG) && Buffers[0] == 1);

    /* Nothing of the caller's stack is part of the request while it waits */
    HOST_CHECK(Wait(Irps[0], &Buffers[0], 0) == STATUS_PENDING && Completed == 1);
    HOST_CHECK(Irps[0]->Tail.Overlay.DriverContext[3] == &Device->WaitQueue);
    QcmCellWake(Device);
    HOST_CHECK(Completed == 2 && Irps[0]->IoStatus.Status == STATUS_SUCCESS && Buffers[0] == 2 && IsListEmpty(&Device->WaitList));

    /* News between two requests */
    QcmCellWake(Device);
    HOST_CHECK(Wait(Irps[0], &Buffers[0], 0) == STATUS_PENDING && Completed == 3 && Buffers[0] == 3);

    /* A program ends, another one goes on waiting */
    Buffers[1] = Buffers[2] = 3;
    Wait(Irps[1], &Buffers[1], 0);
    Wait(Irps[2], &Buffers[2], 1);
    HOST_CHECK(Completed == 3);
    QcmCellStopWaiting(Device, &Files[0]);
    HOST_CHECK(Completed == 4 && Irps[1]->IoStatus.Status == STATUS_CANCELLED && Irps[2]->IoStatus.Status == STATUS_PENDING);

    /* A program does not want to wait any longer */
    Wait(Irps[1], &Buffers[1], 0);
    HOST_CHECK(IoCancelIrp(Irps[1]) && Completed == 5 && Irps[1]->IoStatus.Status == STATUS_CANCELLED);

    /* The device stops */
    Device->Stopping = TRUE;
    QcmCellStopWaiting(Device, NULL);
    HOST_CHECK(Completed == 6 && Irps[2]->IoStatus.Status == STATUS_CANCELLED && IsListEmpty(&Device->WaitList));
    HOST_CHECK(Wait(Irps[0], &Buffers[0], 0) == STATUS_DEVICE_NOT_READY && Completed == 6);
    return HOST_CHECK_DONE();
}
