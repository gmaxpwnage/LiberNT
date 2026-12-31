/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the Qualcomm cellular network adapter tells the system about its modem
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/network/dd/qcomcell/answers.c"
#include <hostrt.h>

static QCN_MODEM Modem;
static QCN_ANSWER Answer;

static
VOID
Start(VOID)
{
    memset(&Modem, 0, sizeof(Modem));
    Modem.Identity.DeviceKnown = Modem.Identity.SimKnown = TRUE;
    Modem.Identity.Radios = (1 << CELLRADIO_RADIO_GSM) | (1 << CELLRADIO_RADIO_UMTS) | (1 << CELLRADIO_RADIO_LTE);
    strcpy(Modem.Identity.Device, "001122334455667");
    strcpy(Modem.Identity.Subscriber, "001019876543210");
    strcpy(Modem.Identity.HomeOperator, "Home");
    Modem.Identity.HomeCountryCode = 1;
    Modem.Identity.HomeNetworkCode = 1;
    Modem.Status.Sim = CELLRADIO_SIM_READY;
    Modem.Status.Online = Modem.Status.PacketAttached = TRUE;
    Modem.Status.Registration = CELLRADIO_REGISTERED;
    Modem.Status.Radio = CELLRADIO_RADIO_LTE;
    Modem.Status.CountryCode = 310;
    Modem.Status.NetworkCode = 26;
    Modem.Status.SignalStrength = -71;
    strcpy(Modem.Status.Operator, "An operator with a very long name");
    strcpy(Modem.Status.OwnNumber, "+15550100");
}

static
BOOLEAN
IsText(const WCHAR *Wide, const char *Text)
{
    while (*Text && *Wide == (WCHAR)*Text)
        ++Wide, ++Text;
    return !*Text && !*Wide;
}

static
VOID
TestSizes(VOID)
{
    /* As the headers of the Windows 10 SDK have them for interface version 2.0 */
    static const struct { QCN_SUBJECT Subject; UCHAR Revision; ULONG Size; } Expected[] =
    {
        { QcnReadiness, 1, 96 }, { QcnRadio, 1, 16 }, { QcnRegistration, 2, 212 }, { QcnPacketService, 1, 24 }, { QcnContext, 2, 28 },
        { QcnSignal, 1, 24 }, { QcnDevice, 2, 352 }, { QcnPin, 1, 20 }, { QcnHomeProvider, 1, 76 }
    };
    ULONG Index, Size;

    Start();
    Modem.Status.OwnNumber[0] = 0;
    for (Index = 0; Index < ARRAYSIZE(Expected); ++Index)
    {
        Size = QcnDescribe(&Modem, Expected[Index].Subject, WWAN_STATUS_SUCCESS, &Answer);
        HOST_CHECK(Size == Expected[Index].Size);
        HOST_CHECK(Answer.Header.Type == NDIS_OBJECT_TYPE_DEFAULT);
        HOST_CHECK(Answer.Header.Revision == Expected[Index].Revision);
        HOST_CHECK(Answer.Header.Size == Expected[Index].Size);
    }
}

static
VOID
TestReadiness(VOID)
{
    static const struct { UCHAR Sim; WWAN_READY_STATE State; WWAN_STATUS Obstacle; } Expected[] =
    {
        { CELLRADIO_SIM_UNKNOWN, WwanReadyStateOff, WWAN_STATUS_NOT_INITIALIZED },
        { CELLRADIO_SIM_ABSENT, WwanReadyStateSimNotInserted, WWAN_STATUS_SIM_NOT_INSERTED },
        { CELLRADIO_SIM_READY, WwanReadyStateInitialized, WWAN_STATUS_SUCCESS },
        { CELLRADIO_SIM_PIN, WwanReadyStateDeviceLocked, WWAN_STATUS_PIN_REQUIRED },
        { CELLRADIO_SIM_PUK, WwanReadyStateDeviceLocked, WWAN_STATUS_PIN_REQUIRED },
        { CELLRADIO_SIM_BAD, WwanReadyStateBadSim, WWAN_STATUS_BAD_SIM },
    };
    const WWAN_READY_INFO *Ready = &Answer.Ready.Info.ReadyInfo;
    ULONG Index;

    Start();
    for (Index = 0; Index < ARRAYSIZE(Expected); ++Index)
    {
        Modem.Status.Sim = Expected[Index].Sim;
        QcnDescribe(&Modem, QcnReadiness, WWAN_STATUS_SUCCESS, &Answer);
        HOST_CHECK(Ready->ReadyState == Expected[Index].State);
        HOST_CHECK(QcnObstacle(&Modem) == Expected[Index].Obstacle);
        HOST_CHECK((Ready->SubscriberId[0] != 0) == (Expected[Index].State == WwanReadyStateInitialized));
    }

    Start();
    HOST_CHECK(QcnDescribe(&Modem, QcnReadiness, WWAN_STATUS_SUCCESS, &Answer) == 96 + 32);
    HOST_CHECK(Answer.Header.Size == 96);
    HOST_CHECK(IsText(Ready->SubscriberId, "001019876543210"));
    HOST_CHECK(Ready->TNListHeader.ElementType == WwanStructTN);
    HOST_CHECK(Ready->TNListHeader.ElementCount == 1);
    HOST_CHECK(IsText((const WCHAR *)(&Answer.Ready.Info + 1), "+15550100"));

    strcpy(Modem.Status.OwnNumber, "+155501000000001");
    HOST_CHECK(QcnDescribe(&Modem, QcnReadiness, WWAN_STATUS_SUCCESS, &Answer) == 96);
    HOST_CHECK(Ready->TNListHeader.ElementCount == 0);

    Modem.Identity.SimKnown = FALSE;
    QcnDescribe(&Modem, QcnReadiness, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Ready->ReadyState == WwanReadyStateOff);

    Modem.Status.Failed = TRUE;
    QcnDescribe(&Modem, QcnReadiness, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Ready->ReadyState == WwanReadyStateFailure);
    HOST_CHECK(QcnObstacle(&Modem) == WWAN_STATUS_FAILURE);
}

static
VOID
TestNetwork(VOID)
{
    const WWAN_REGISTRATION_STATE *Registration = &Answer.Registration.RegistrationState;
    const WWAN_PACKET_SERVICE *Packet = &Answer.Packet.PacketService;

    Start();
    QcnDescribe(&Modem, QcnRegistration, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Registration->RegisterState == WwanRegisterStateHome);
    HOST_CHECK(IsText(Registration->ProviderId, "31026"));
    HOST_CHECK(IsText(Registration->ProviderName, "An operator with a v"));
    HOST_CHECK(Registration->WwanRegFlags & WWAN_REG_FLAGS_NO_MANUAL_REG);
    Modem.Identity.NetworkHasThreeDigits = TRUE;
    Modem.Status.Roaming = TRUE;
    QcnDescribe(&Modem, QcnRegistration, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Registration->RegisterState == WwanRegisterStateRoaming);
    HOST_CHECK(IsText(Registration->ProviderId, "310026"));

    QcnDescribe(&Modem, QcnPacketService, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Packet->PacketServiceState == WwanPacketServiceStateAttached);
    HOST_CHECK(Packet->CurrentDataClass == WWAN_DATA_CLASS_LTE);

    QcnDescribe(&Modem, QcnHomeProvider, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(IsText(Answer.Home.Provider.ProviderId, "00101"));
    HOST_CHECK(IsText(Answer.Home.Provider.ProviderName, "Home"));
    HOST_CHECK(Answer.Home.Provider.ProviderState == WWAN_PROVIDER_STATE_HOME);

    Modem.Status.Registration = CELLRADIO_SEARCHING;
    QcnDescribe(&Modem, QcnRegistration, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Registration->RegisterState == WwanRegisterStateSearching);
    HOST_CHECK(Registration->ProviderId[0] == 0);
    QcnDescribe(&Modem, QcnPacketService, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Packet->PacketServiceState == WwanPacketServiceStateDetached);
    HOST_CHECK(Packet->CurrentDataClass == WWAN_DATA_CLASS_NONE);

    Modem.Status.Online = FALSE;
    QcnDescribe(&Modem, QcnRegistration, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Registration->RegisterState == WwanRegisterStateDeregistered);
    QcnDescribe(&Modem, QcnRadio, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Answer.Radio.RadioState.SwRadioState == WwanRadioOff);
    HOST_CHECK(Answer.Radio.RadioState.HwRadioState == WwanRadioOn);
}

static
VOID
TestSignal(VOID)
{
    static const struct { LONG Power; ULONG Coded; } Expected[] =
    {
        { 0, 99 }, { -128, 0 }, { -113, 0 }, { -112, 0 }, { -111, 1 }, { -71, 21 }, { -52, 30 }, { -51, 31 }, { -20, 31 }
    };
    ULONG Index;

    Start();
    for (Index = 0; Index < ARRAYSIZE(Expected); ++Index)
    {
        Modem.Status.SignalStrength = Expected[Index].Power;
        QcnDescribe(&Modem, QcnSignal, WWAN_STATUS_SUCCESS, &Answer);
        HOST_CHECK(Answer.Signal.SignalState.Rssi == Expected[Index].Coded);
        HOST_CHECK(Answer.Signal.SignalState.ErrorRate == WWAN_ERROR_RATE_UNKNOWN);
    }
    Modem.Status.Registration = CELLRADIO_SEARCHING;
    QcnDescribe(&Modem, QcnSignal, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Answer.Signal.SignalState.Rssi == WWAN_RSSI_UNKNOWN);

    Modem.SignalThreshold = 3;
    Modem.SignalInterval = 30;
    HOST_CHECK(!QcnSignalIsNews(&Modem, 10, 10, 100000));
    HOST_CHECK(!QcnSignalIsNews(&Modem, 10, 12, 29999));
    HOST_CHECK(QcnSignalIsNews(&Modem, 10, 12, 30000));
    HOST_CHECK(QcnSignalIsNews(&Modem, 10, 7, 0));
    HOST_CHECK(QcnSignalIsNews(&Modem, 10, WWAN_RSSI_UNKNOWN, 0));
    Modem.SignalThreshold = Modem.SignalInterval = WWAN_RSSI_DISABLE;
    HOST_CHECK(!QcnSignalIsNews(&Modem, 10, 31, 100000));
}

static
VOID
TestPin(VOID)
{
    const WWAN_PIN_INFO *Pin = &Answer.Pin.PinInfo;

    Start();
    QcnDescribe(&Modem, QcnPin, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Pin->PinType == WwanPinTypeNone);
    HOST_CHECK(Pin->PinState == WwanPinStateNone);
    Modem.Status.Sim = CELLRADIO_SIM_PIN;
    Modem.Status.SimAttempts = 3;
    QcnDescribe(&Modem, QcnPin, WWAN_STATUS_SUCCESS, &Answer);
    HOST_CHECK(Pin->PinType == WwanPinTypePin1);
    HOST_CHECK(Pin->PinState == WwanPinStateEnter);
    HOST_CHECK(Pin->AttemptsRemaining == 3);
}

int
main(void)
{
    TestSizes();
    TestReadiness();
    TestNetwork();
    TestSignal();
    TestPin();
    return HOST_CHECK_DONE();
}
