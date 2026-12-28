/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     An endpoint is paused although the controller's frame counter stands still, as with nothing on its ports
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/usb/usbport/usbport.h"
#include "drivers/usb/usbport/usbport.c"
#include "drivers/usb/usbport/endpoint.c"
#include "drivers/usb/usbport/debug.c"
#include <hostrt.h>

static USBPORT_DEVICE_EXTENSION Extension;
static USBPORT_MINIPORT_INTERFACE Interface;
static DEVICE_OBJECT Fdo;
static ULONG Frame;

static ULONG NTAPI GetFrame(PVOID MiniPortExtension)
{
    return Frame;
}

static VOID NTAPI SetState(PVOID MiniPortExtension, PVOID MiniPortEndpoint, ULONG State)
{
}

static VOID NTAPI NextFrame(PVOID MiniPortExtension)
{
}

static VOID RunDpc(VOID)
{
    KIRQL OldIrql = KfRaiseIrql(DISPATCH_LEVEL);

    USBPORT_IsrDpcHandler(&Fdo, FALSE);
    KeLowerIrql(OldIrql);
}

static PUSBPORT_ENDPOINT Pause(ULONG MiniPortFlags)
{
    static struct
    {
        USBPORT_ENDPOINT Endpoint;
        UCHAR MiniPort[64];
    } Memory;
    PUSBPORT_ENDPOINT Endpoint = &Memory.Endpoint;

    RtlZeroMemory(&Extension, sizeof(Extension));
    RtlZeroMemory(&Memory, sizeof(Memory));
    Interface.Packet.MiniPortFlags = MiniPortFlags;
    Interface.Packet.Get32BitFrameNumber = GetFrame;
    Interface.Packet.SetEndpointState = SetState;
    Interface.Packet.InterruptNextSOF = NextFrame;
    Fdo.DeviceExtension = &Extension;
    Extension.MiniPortInterface = &Interface;
    Extension.IsrDpcHandlerCounter = -1;
    InitializeListHead(&Extension.EpStateChangeList);
    InitializeListHead(&Extension.WorkerList);
    Endpoint->FdoDevice = &Fdo;
    Endpoint->LockCounter = -1;
    Endpoint->EndpointProperties.TransferType = USBPORT_TRANSFER_TYPE_INTERRUPT;
    Endpoint->StateLast = Endpoint->StateNext = USBPORT_ENDPOINT_ACTIVE;
    USBPORT_SetEndpointState(Endpoint, USBPORT_ENDPOINT_PAUSED);
    return Endpoint;
}

int main(void)
{
    PUSBPORT_ENDPOINT Endpoint;

    Frame = 100;
    HostSetInterruptTime(1000000);

    /* The counter runs: the next frame is enough */
    Endpoint = Pause(USB_MINIPORT_FLAGS_USB3);
    RunDpc();
    HOST_CHECK_MSG(Endpoint->StateLast == USBPORT_ENDPOINT_ACTIVE, "paused within the frame of the request");
    Frame++;
    RunDpc();
    HOST_CHECK(Endpoint->StateLast == USBPORT_ENDPOINT_PAUSED);

    /* It stands still: xHCI has stopped the endpoint before the request returned */
    Endpoint = Pause(USB_MINIPORT_FLAGS_USB3);
    RunDpc();
    HOST_CHECK_MSG(Endpoint->StateLast == USBPORT_ENDPOINT_ACTIVE, "paused before a frame could have passed");
    HostSetInterruptTime(KeQueryInterruptTime() + 10 * 10000);
    RunDpc();
    HOST_CHECK_MSG(Endpoint->StateLast == USBPORT_ENDPOINT_PAUSED, "never paused while the frame counter stands still");
    HOST_CHECK(IsListEmpty(&Extension.EpStateChangeList));

    /* Other controllers only stop an endpoint at a frame boundary */
    Endpoint = Pause(0);
    HostSetInterruptTime(KeQueryInterruptTime() + 10 * 10000);
    RunDpc();
    HOST_CHECK_MSG(Endpoint->StateLast == USBPORT_ENDPOINT_ACTIVE, "paused without the frame that the controller needs");
    return HOST_CHECK_DONE();
}
