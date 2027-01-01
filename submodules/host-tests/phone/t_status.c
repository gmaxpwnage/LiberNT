/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the Phone app says about the connection and asks of the service
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <string.h>
#include <hostcheck.h>
#include <libernt/drivers/cellradio.h>
#include "base/applications/phone/pdu.h"

static CELLRADIO_STATUS Driver;
static CELLRADIO_REQUEST Asked;

static DWORD PhoneSvcGetStatus(HANDLE Radio, DWORD Size, BYTE *Status)
{
    (void)Radio;
    HOST_CHECK(Size == sizeof(Driver));
    memcpy(Status, &Driver, sizeof(Driver));
    return 0;
}

static DWORD PhoneSvcRequest(HANDLE Radio, DWORD Size, BYTE *Request, DWORD *Number)
{
    (void)Radio;
    HOST_CHECK(Size == sizeof(Asked));
    memcpy(&Asked, Request, sizeof(Asked));
    *Number = 7;
    return 0;
}

#define PhoneSvcWait(...) 1
#define PhoneSvcGetItem(...) 1
#define PhoneSvcRemoveItems(...) 1
#define HeapAlloc(...) NULL
#define HeapFree(...) ((void)0)
#define SetLastError(Error) ((void)(Error))
#define PduEncode(...) 0
#include "base/applications/phone/client.c"

static UINT Say(UCHAR Sim, ULONG Registration)
{
    CELLRADIO_STATUS Status;

    Driver.Sim = Sim;
    Driver.Registration = Registration;
    HOST_CHECK(PhoneGetStatus(NULL, &Status));
    return PhoneStatusString(&Status);
}

int main(void)
{
    static const ULONG Offline[] = { 0, CELLRADIO_SEARCHING, CELLRADIO_DENIED, CELLRADIO_UNKNOWN };
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(Offline); ++Index)
    {
        HOST_CHECK(Say(CELLRADIO_SIM_ABSENT, Offline[Index]) == IDS_NO_SIM);
        HOST_CHECK(Say(CELLRADIO_SIM_UNKNOWN, Offline[Index]) == IDS_SEARCHING);
        HOST_CHECK(Say(CELLRADIO_SIM_READY, Offline[Index]) == IDS_SEARCHING);
    }
    /* The card was taken out, and the registration is still the old one */
    HOST_CHECK(Say(CELLRADIO_SIM_ABSENT, CELLRADIO_REGISTERED) == IDS_NO_SIM);
    HOST_CHECK(Say(CELLRADIO_SIM_READY, CELLRADIO_REGISTERED) == IDS_STATUS);
    /* Put back in */
    HOST_CHECK(Say(CELLRADIO_SIM_READY, CELLRADIO_SEARCHING) == IDS_SEARCHING);
    HOST_CHECK(PhoneSendTones(NULL, 3, L"1*0#") == 7);
    HOST_CHECK(Asked.Kind == CellRadioSendTones && Asked.Call == 3 && !strcmp(Asked.Number, "1*0#"));
    HOST_CHECK(PhoneMute(NULL, TRUE) == 7 && Asked.Kind == CellRadioMute && Asked.Call);
    HOST_CHECK(PhoneMute(NULL, FALSE) == 7 && Asked.Kind == CellRadioMute && !Asked.Call);
    HOST_CHECK(PhoneDial(NULL, L"+1 (555) 010-1234") == 7 && Asked.Kind == CellRadioDial && !strcmp(Asked.Number, "+15550101234"));
    HOST_CHECK(!PhoneDial(NULL, L"BANK") && !PhoneDial(NULL, L""));
    return HOST_CHECK_DONE();
}
