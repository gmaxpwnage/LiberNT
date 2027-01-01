/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     An endpoint is paused although the controller's frame counter stands still, as with nothing on its ports
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "usbport_fixture.h"

static USBPORT_DEVICE Device;
static USBPORT_PIPE Pipe;

/* The controller interrupts, but its frame number stays as it is */
static VOID Interrupt(VOID)
{
    KIRQL OldIrql;

    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
    USBPORT_RunInterruptWork(&Fdo, FALSE);
    KeLowerIrql(OldIrql);
}

static PUSBPORT_ENDPOINT Pause(ULONG MiniportFlags)
{
    PUSBPORT_ENDPOINT Endpoint;

    StartController(MiniportFlags, TOTAL_USB20_BUS_BANDWIDTH);
    InitDevice(&Device, UsbFullSpeed, 1);
    InitPipe(&Pipe, USB_ENDPOINT_TYPE_INTERRUPT, 0x81, 64, 1);
    Endpoint = OpenEndpointOf(&Device, &Pipe);
    SetStateOf(Endpoint, USBPORT_ENDPOINT_PAUSED);
    return Endpoint;
}

int main(void)
{
    PUSBPORT_CONTROLLER Extension = &Controller.Extension;
    PUSBPORT_ENDPOINT Endpoint;

    HostSetInterruptTime(1000000);

    /* The counter runs: the next frame is enough */
    Endpoint = Pause(USB_MINIPORT_FLAGS_USB3);
    Interrupt();
    HOST_CHECK_MSG(StateOf(Endpoint) == USBPORT_ENDPOINT_UNKNOWN, "paused within the frame of the request");
    NextFrame();
    HOST_CHECK(StateOf(Endpoint) == USBPORT_ENDPOINT_PAUSED);

    /* It stands still: xHCI has stopped the endpoint before the request returned */
    Endpoint = Pause(USB_MINIPORT_FLAGS_USB3);
    Interrupt();
    HOST_CHECK_MSG(StateOf(Endpoint) == USBPORT_ENDPOINT_UNKNOWN, "paused before a frame could have passed");
    HostSetInterruptTime(KeQueryInterruptTime() + 10 * 10000);
    Interrupt();
    HOST_CHECK_MSG(StateOf(Endpoint) == USBPORT_ENDPOINT_PAUSED, "never paused while the frame counter stands still");
    HOST_CHECK(IsListEmpty(&Extension->ChangingEndpoints));

    /* Other controllers only stop an endpoint at a frame boundary */
    Endpoint = Pause(0);
    HostSetInterruptTime(KeQueryInterruptTime() + 10 * 10000);
    Interrupt();
    HOST_CHECK_MSG(StateOf(Endpoint) == USBPORT_ENDPOINT_UNKNOWN, "paused without the frame that the controller needs");
    return HOST_CHECK_DONE();
}
