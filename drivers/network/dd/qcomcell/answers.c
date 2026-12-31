/*
 * PROJECT:     LiberNT Qualcomm Cellular Network Adapter Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The modem in the terms of the mobile broadband interface
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "answers.h"

static
VOID
QcnWiden(
    _Out_writes_(Capacity) PWCHAR To,
    _In_ ULONG Capacity,
    _In_z_ PCSTR From)
{
    ULONG Index;

    for (Index = 0; Index + 1 < Capacity && From[Index]; ++Index)
        To[Index] = (UCHAR)From[Index];
    To[Index] = UNICODE_NULL;
}

static
VOID
QcnNameProvider(
    _Out_writes_(WWAN_PROVIDERID_LEN) PWCHAR Id,
    _In_ ULONG Country,
    _In_ ULONG Network,
    _In_ BOOLEAN ThreeDigits)
{
    ULONG Count = 0, Divisor;

    if (!Country || Country > 999 || Network > 999)
        return;
    for (Divisor = 100; Divisor; Divisor /= 10)
        Id[Count++] = (WCHAR)(L'0' + Country / Divisor % 10);
    for (Divisor = (ThreeDigits || Network > 99) ? 100 : 10; Divisor; Divisor /= 10)
        Id[Count++] = (WCHAR)(L'0' + Network / Divisor % 10);
    ASSERT(Count < WWAN_PROVIDERID_LEN);
}

static
ULONG
QcnDataClass(
    _In_ ULONG Radios)
{
    ULONG Class = WWAN_DATA_CLASS_NONE;

    if (Radios & (1UL << CELLRADIO_RADIO_GSM))
        Class |= WWAN_DATA_CLASS_GPRS;
    if (Radios & (1UL << CELLRADIO_RADIO_UMTS))
        Class |= WWAN_DATA_CLASS_UMTS;
    if (Radios & (1UL << CELLRADIO_RADIO_LTE))
        Class |= WWAN_DATA_CLASS_LTE;
    return Class;
}

static
WWAN_READY_STATE
QcnReadyState(
    _In_ const QCN_MODEM *Modem)
{
    if (Modem->Status.Failed)
        return WwanReadyStateFailure;
    if (!Modem->Identity.DeviceKnown)
        return WwanReadyStateOff;
    switch (Modem->Status.Sim)
    {
        case CELLRADIO_SIM_READY:
            return Modem->Identity.SimKnown ? WwanReadyStateInitialized : WwanReadyStateOff;
        case CELLRADIO_SIM_ABSENT:
            return WwanReadyStateSimNotInserted;
        case CELLRADIO_SIM_BAD:
            return WwanReadyStateBadSim;
        case CELLRADIO_SIM_PIN:
        case CELLRADIO_SIM_PUK:
            return WwanReadyStateDeviceLocked;
        default:
            return WwanReadyStateOff;
    }
}

WWAN_STATUS
QcnObstacle(
    _In_ const QCN_MODEM *Modem)
{
    switch (QcnReadyState(Modem))
    {
        case WwanReadyStateInitialized:
            return WWAN_STATUS_SUCCESS;
        case WwanReadyStateSimNotInserted:
            return WWAN_STATUS_SIM_NOT_INSERTED;
        case WwanReadyStateBadSim:
            return WWAN_STATUS_BAD_SIM;
        case WwanReadyStateDeviceLocked:
            return WWAN_STATUS_PIN_REQUIRED;
        case WwanReadyStateFailure:
            return WWAN_STATUS_FAILURE;
        default:
            return WWAN_STATUS_NOT_INITIALIZED;
    }
}

static
ULONG
QcnSignalStrength(
    _In_ const CELLRADIO_STATUS *Status)
{
    if (Status->Registration != CELLRADIO_REGISTERED || Status->SignalStrength >= 0)
        return WWAN_RSSI_UNKNOWN;
    if (Status->SignalStrength <= -113)
        return WWAN_RSSI_VALID_MIN;
    return min((ULONG)(Status->SignalStrength + 113) / 2, WWAN_RSSI_VALID_MAX);
}

BOOLEAN
QcnSignalIsNews(
    _In_ const QCN_MODEM *Modem,
    _In_ ULONG Before,
    _In_ ULONG Now,
    _In_ ULONG64 Milliseconds)
{
    if (Before == Now)
        return FALSE;
    if (Before == WWAN_RSSI_UNKNOWN || Now == WWAN_RSSI_UNKNOWN)
        return TRUE;
    if (Modem->SignalThreshold && (Before > Now ? Before - Now : Now - Before) >= Modem->SignalThreshold)
        return TRUE;
    return Modem->SignalInterval && Milliseconds >= Modem->SignalInterval * 1000ULL;
}

static
WWAN_REGISTER_STATE
QcnRegisterState(
    _In_ const CELLRADIO_STATUS *Status)
{
    if (!Status->Online)
        return WwanRegisterStateDeregistered;
    switch (Status->Registration)
    {
        case CELLRADIO_NOT_REGISTERED:
            return WwanRegisterStateDeregistered;
        case CELLRADIO_REGISTERED:
            return Status->Roaming ? WwanRegisterStateRoaming : WwanRegisterStateHome;
        case CELLRADIO_SEARCHING:
            return WwanRegisterStateSearching;
        case CELLRADIO_DENIED:
            return WwanRegisterStateDenied;
        default:
            return WwanRegisterStateUnknown;
    }
}

static
VOID
QcnDescribeDevice(
    _In_ const QCCELL_IDENTITY *Identity,
    _Inout_ PWWAN_DEVICE_CAPS Device)
{
    Device->WwanDeviceType = WwanDeviceTypeEmbedded;
    Device->WwanCellularClass = WwanCellularClassGsm;
    Device->WwanVoiceClass = WwanVoiceClassSimultaneousVoiceData;
    Device->WwanSimClass = WwanSimClassSimRemovable;
    Device->WwanDataClass = QcnDataClass(Identity->Radios);
    Device->WwanGsmBandClass = WWAN_BAND_CLASS_UNKNOWN;
    Device->WwanCdmaBandClass = WWAN_BAND_CLASS_UNKNOWN;
    /* TODO: text messages, and the choice of a network */
    Device->WwanSmsCaps = WWAN_SMS_CAPS_NONE;
    Device->WwanControlCaps = WWAN_CTRL_CAPS_NONE;
    QcnWiden(Device->DeviceId, WWAN_DEVICEID_LEN, Identity->Device);
    QcnWiden(Device->Manufacturer, WWAN_MANUFACTURER_LEN, Identity->Manufacturer);
    QcnWiden(Device->Model, WWAN_MODEL_LEN, Identity->Model);
    QcnWiden(Device->FirmwareInfo, WWAN_FIRMWARE_LEN, Identity->Firmware);
    Device->MaxActivatedContexts = 1;
    Device->WwanAuthAlgoCaps = WWAN_AUTH_ALGO_CAPS_NONE;
    Device->CellularClassListHeader.ElementType = WwanStructCellularClass;
}

ULONG
QcnDescribe(
    _In_ const QCN_MODEM *Modem,
    _In_ QCN_SUBJECT Subject,
    _In_ WWAN_STATUS Status,
    _Out_ PQCN_ANSWER Answer)
{
    const QCCELL_IDENTITY *Identity = &Modem->Identity;
    const CELLRADIO_STATUS *State = &Modem->Status;
    BOOLEAN Registered = State->Online && State->Registration == CELLRADIO_REGISTERED;
    ULONG Size = 0;

    RtlZeroMemory(Answer, sizeof(*Answer));
    Answer->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Answer->Header.Revision = 1;
    switch (Subject)
    {
        case QcnReadiness:
        {
            PWWAN_READY_INFO Ready = &Answer->Ready.Info.ReadyInfo;

            C_ASSERT(FIELD_OFFSET(QCN_ANSWER, Ready.Number) == sizeof(NDIS_WWAN_READY_INFO));
            Answer->Header.Size = sizeof(Answer->Ready.Info);
            Ready->ReadyState = QcnReadyState(Modem);
            Ready->EmergencyMode = WwanEmergencyModeOff;
            Ready->CdmaShortMsgSize = WWAN_CDMA_SHORT_MSG_SIZE_UNKNOWN;
            Ready->TNListHeader.ElementType = WwanStructTN;
            if (Ready->ReadyState != WwanReadyStateInitialized)
                return Answer->Header.Size;
            QcnWiden(Ready->SubscriberId, WWAN_SUBSCRIBERID_LEN, Identity->Subscriber);
            QcnWiden(Ready->SimIccId, WWAN_SIMICCID_LEN, Identity->Sim);
            /* Part of a number would be a wrong number */
            if (!State->OwnNumber[0] || strlen(State->OwnNumber) >= WWAN_TN_LEN)
                return Answer->Header.Size;
            Ready->TNListHeader.ElementCount = 1;
            QcnWiden(Answer->Ready.Number, WWAN_TN_LEN, State->OwnNumber);
            return sizeof(Answer->Ready);
        }

        case QcnRadio:
            Size = sizeof(Answer->Radio);
            Answer->Radio.uStatus = Status;
            Answer->Radio.RadioState.HwRadioState = WwanRadioOn;
            Answer->Radio.RadioState.SwRadioState = State->Online ? WwanRadioOn : WwanRadioOff;
            break;

        case QcnRegistration:
        {
            PWWAN_REGISTRATION_STATE Registration = &Answer->Registration.RegistrationState;

            Size = sizeof(Answer->Registration);
            Answer->Header.Revision = NDIS_WWAN_REGISTRATION_STATE_REVISION_2;
            Answer->Registration.uStatus = Status;
            Registration->RegisterState = QcnRegisterState(State);
            Registration->RegisterMode = WwanRegisterModeAutomatic;
            Registration->WwanRegFlags = WWAN_REG_FLAGS_NO_MANUAL_REG | WWAN_REG_FLAGS_PS_AUTO_ATTACH;
            Registration->CurrentCellularClass = WwanCellularClassGsm;
            if (!Registered)
                break;
            QcnNameProvider(Registration->ProviderId, State->CountryCode, State->NetworkCode, Identity->NetworkHasThreeDigits);
            QcnWiden(Registration->ProviderName, WWAN_PROVIDERNAME_LEN, State->Operator);
            break;
        }

        case QcnPacketService:
            Size = sizeof(Answer->Packet);
            Answer->Packet.uStatus = Status;
            Answer->Packet.PacketService.PacketServiceState = WwanPacketServiceStateDetached;
            if (!Registered)
                break;
            /* The best that the cell offers is not told, only what is in use */
            Answer->Packet.PacketService.AvailableDataClass = State->Radio < 32 ? QcnDataClass(1UL << State->Radio) : WWAN_DATA_CLASS_NONE;
            if (!State->PacketAttached)
                break;
            Answer->Packet.PacketService.PacketServiceState = WwanPacketServiceStateAttached;
            Answer->Packet.PacketService.CurrentDataClass = Answer->Packet.PacketService.AvailableDataClass;
            break;

        case QcnContext:
            Size = sizeof(Answer->Context);
            Answer->Header.Revision = NDIS_WWAN_CONTEXT_STATE_REVISION_2;
            Answer->Context.uStatus = Status;
            Answer->Context.ContextState.ConnectionId = Modem->ConnectionId;
            Answer->Context.ContextState.ActivationState = Modem->Activation;
            Answer->Context.ContextState.VoiceCallState = WwanVoiceCallStateNone;
            Answer->Context.ContextState.IPType = WwanIPTypeIPv4;
            break;

        case QcnSignal:
            Size = sizeof(Answer->Signal);
            Answer->Signal.uStatus = Status;
            Answer->Signal.SignalState.Rssi = QcnSignalStrength(State);
            Answer->Signal.SignalState.ErrorRate = WWAN_ERROR_RATE_UNKNOWN;
            Answer->Signal.SignalState.RssiInterval = Modem->SignalInterval;
            Answer->Signal.SignalState.RssiThreshold = Modem->SignalThreshold;
            break;

        case QcnDevice:
            Size = sizeof(Answer->Device);
            Answer->Header.Revision = NDIS_WWAN_DEVICE_CAPS_REVISION_2;
            Answer->Device.uStatus = Status;
            QcnDescribeDevice(Identity, &Answer->Device.DeviceCaps);
            break;

        case QcnPin:
            Size = sizeof(Answer->Pin);
            Answer->Pin.uStatus = Status;
            if (State->Sim != CELLRADIO_SIM_PIN && State->Sim != CELLRADIO_SIM_PUK)
                break;
            Answer->Pin.PinInfo.PinType = State->Sim == CELLRADIO_SIM_PIN ? WwanPinTypePin1 : WwanPinTypePuk1;
            Answer->Pin.PinInfo.PinState = WwanPinStateEnter;
            Answer->Pin.PinInfo.AttemptsRemaining = State->SimAttempts;
            break;

        case QcnHomeProvider:
            Size = sizeof(Answer->Home);
            Answer->Home.uStatus = Status;
            if (Status != WWAN_STATUS_SUCCESS)
                break;
            QcnNameProvider(Answer->Home.Provider.ProviderId, Identity->HomeCountryCode, Identity->HomeNetworkCode, Identity->HomeHasThreeDigits);
            QcnWiden(Answer->Home.Provider.ProviderName, WWAN_PROVIDERNAME_LEN, Identity->HomeOperator);
            Answer->Home.Provider.ProviderState = WWAN_PROVIDER_STATE_HOME;
            if (Registered && !State->Roaming)
                Answer->Home.Provider.ProviderState |= WWAN_PROVIDER_STATE_VISIBLE | WWAN_PROVIDER_STATE_REGISTERED;
            Answer->Home.Provider.WwanDataClass = QcnDataClass(Identity->Radios);
            break;

        default:
            ASSERT(FALSE);
    }
    Answer->Header.Size = (USHORT)Size;
    return Size;
}
