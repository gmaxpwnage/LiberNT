/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A USB camera asks to be called again only when it has given a frame, otherwise AVStream calls it without end
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/usb/lntuvc/pin.c"
#include <hostrt.h>

static UCHAR Pixels[16], Target[16];
static KSSTREAM_HEADER Header;
static KSSTREAM_POINTER Leading;
static BOOLEAN HasLeading, Locked;
static ULONG Advanced;

PKSSTREAM_POINTER NTAPI KsPinGetLeadingEdgeStreamPointer(PKSPIN Pin, KSSTREAM_POINTER_STATE State)
{
    if (!HasLeading)
        return NULL;
    HOST_CHECK(!Locked);
    Locked = TRUE;
    return &Leading;
}

VOID NTAPI KsStreamPointerUnlock(PKSSTREAM_POINTER Pointer, BOOLEAN Eject)
{
    HOST_CHECK(Locked && !Eject);
    Locked = FALSE;
}

VOID NTAPI KsStreamPointerAdvanceOffsetsAndUnlock(PKSSTREAM_POINTER Pointer, ULONG In, ULONG Out, BOOLEAN Eject)
{
    HOST_CHECK(Locked && Eject && Out == sizeof(Pixels));
    Locked = FALSE;
    Advanced++;
}

int main(void)
{
    static UVC_PIN Context;
    static KSPIN Pin;

    Pin.Context = &Context;
    Header.Size = sizeof(Header);
    Leading.StreamHeader = &Header;
    Leading.OffsetOut.Data = Target;
    Leading.OffsetOut.Remaining = sizeof(Target);
    HasLeading = TRUE;
    HOST_CHECK(UvcPinProcess(&Pin) == STATUS_PENDING);

    /* A program waits for a picture and there is none, as after the camera was pulled out */
    Context.Prepared = TRUE;
    HOST_CHECK(UvcPinProcess(&Pin) == STATUS_PENDING);

    memset(Pixels, 0x5a, sizeof(Pixels));
    Context.Slots[0].Data = Pixels;
    Context.Slots[0].Used = sizeof(Pixels);
    Context.ReadySlot = &Context.Slots[0];
    HOST_CHECK(UvcPinProcess(&Pin) == STATUS_PENDING);
    HOST_CHECK(Advanced == 1 && !Locked && !memcmp(Pixels, Target, sizeof(Pixels)) && Header.DataUsed == sizeof(Pixels));

    /* The frame does not fit */
    Leading.OffsetOut.Remaining = sizeof(Target) - 1;
    Context.ReadySlot = &Context.Slots[0];
    HOST_CHECK(UvcPinProcess(&Pin) == STATUS_PENDING);
    HOST_CHECK(Advanced == 1 && !Locked && Context.FramesDropped == 1);
    return HOST_CHECK_DONE();
}
