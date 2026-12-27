/*
 * PROJECT:     LiberNT DDK
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Mobile broadband definitions, interface version 2.0
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* TODO: fields and values after interface version 2.0 (NDIS 6.30) */

typedef ULONG WWAN_STATUS;

#define WWAN_STATUS_SUCCESS                  STATUS_SUCCESS
#define WWAN_STATUS_BUSY                     0xC0040002
#define WWAN_STATUS_FAILURE                  0xC0040003
#define WWAN_STATUS_SIM_NOT_INSERTED         0xC0040004
#define WWAN_STATUS_BAD_SIM                  0xC0040005
#define WWAN_STATUS_PIN_REQUIRED             0xC0040006
#define WWAN_STATUS_PIN_DISABLED             0x40040007
#define WWAN_STATUS_NOT_REGISTERED           0x40040008
#define WWAN_STATUS_PROVIDERS_NOT_FOUND      0x40040009
#define WWAN_STATUS_NO_DEVICE_SUPPORT        0xC004000a
#define WWAN_STATUS_PROVIDER_NOT_VISIBLE     0x4004000b
#define WWAN_STATUS_DATA_CLASS_NOT_AVAILABLE 0x4004000c
#define WWAN_STATUS_PACKET_SVC_DETACHED      0xC004000d
#define WWAN_STATUS_MAX_ACTIVATED_CONTEXTS   0xC004000e
#define WWAN_STATUS_NOT_INITIALIZED          0xC004000f
#define WWAN_STATUS_VOICE_CALL_IN_PROGRESS   0x40040010
#define WWAN_STATUS_CONTEXT_NOT_ACTIVATED    0xC0040011
#define WWAN_STATUS_SERVICE_NOT_ACTIVATED    0xC0040012
#define WWAN_STATUS_INVALID_ACCESS_STRING    0xC0040013
#define WWAN_STATUS_INVALID_USER_NAME_PWD    0xC0040014
#define WWAN_STATUS_RADIO_POWER_OFF          0xC0040015
#define WWAN_STATUS_INVALID_PARAMETERS       0xC0040016
#define WWAN_STATUS_READ_FAILURE             0xC0040017
#define WWAN_STATUS_WRITE_FAILURE            0xC0040018

#define WWAN_MAJOR_VERSION_2  2
#define WWAN_MINOR_VERSION_0  0
#define WWAN_DRIVER_CAPS_NONE 0x00000000

#define WWAN_MANUFACTURER_LEN      32
#define WWAN_MODEL_LEN             32
#define WWAN_FIRMWARE_LEN          32
#define WWAN_DEVICEID_LEN          18
#define WWAN_CUSTOM_DATA_CLASS_LEN 12
#define WWAN_CUSTOM_BAND_CLASS_LEN 20
#define WWAN_PROVIDERID_LEN        7
#define WWAN_PROVIDERNAME_LEN      21
#define WWAN_ROAMTEXT_LEN          64
#define WWAN_ACCESSSTRING_LEN      101
#define WWAN_USERNAME_LEN          256
#define WWAN_PASSWORD_LEN          256
#define WWAN_SUBSCRIBERID_LEN      16
#define WWAN_PIN_LEN               17
#define WWAN_SIMICCID_LEN          21
#define WWAN_TN_LEN                16

#define WWAN_DATA_CLASS_NONE   0x00000000
#define WWAN_DATA_CLASS_GPRS   0x00000001
#define WWAN_DATA_CLASS_EDGE   0x00000002
#define WWAN_DATA_CLASS_UMTS   0x00000004
#define WWAN_DATA_CLASS_HSDPA  0x00000008
#define WWAN_DATA_CLASS_HSUPA  0x00000010
#define WWAN_DATA_CLASS_LTE    0x00000020
#define WWAN_DATA_CLASS_CUSTOM 0x80000000

#define WWAN_BAND_CLASS_UNKNOWN          0x00000000
#define WWAN_CTRL_CAPS_NONE              0x00000000
#define WWAN_CTRL_CAPS_REG_MANUAL        0x00000001
#define WWAN_CTRL_CAPS_HW_RADIO_SWITCH   0x00000002
#define WWAN_SMS_CAPS_NONE               0x00000000
#define WWAN_SMS_CAPS_PDU_RECEIVE        0x00000001
#define WWAN_SMS_CAPS_PDU_SEND           0x00000002
#define WWAN_AUTH_ALGO_CAPS_NONE         0x00000000
#define WWAN_CDMA_SHORT_MSG_SIZE_UNKNOWN 0

#define WWAN_PROVIDER_STATE_UNKNOWN    0x00000000
#define WWAN_PROVIDER_STATE_HOME       0x00000001
#define WWAN_PROVIDER_STATE_FORBIDDEN  0x00000002
#define WWAN_PROVIDER_STATE_PREFERRED  0x00000004
#define WWAN_PROVIDER_STATE_VISIBLE    0x00000008
#define WWAN_PROVIDER_STATE_REGISTERED 0x00000010

#define WWAN_REG_FLAGS_NONE           0x00000000
#define WWAN_REG_FLAGS_NO_MANUAL_REG  0x00000001
#define WWAN_REG_FLAGS_PS_AUTO_ATTACH 0x00000002

#define WWAN_RSSI_VALID_MIN     0
#define WWAN_RSSI_VALID_MAX     31
#define WWAN_RSSI_UNKNOWN       99
#define WWAN_ERROR_RATE_UNKNOWN 99
#define WWAN_RSSI_DEFAULT       0xffffffff
#define WWAN_RSSI_DISABLE       0

typedef enum _WWAN_STRUCT_TYPE
{
    WwanStructTN = 0,
    WwanStructContext,
    WwanStructProvider,
    WwanStructSmsPdu,
    WwanStructReserved0,
    WwanStructReserved1,
    WwanStructReserved2,
    WwanStructSmsCdma,
    WwanStructReserved3,
    WwanStructDeviceServiceEntry,
    WwanStructProvider2,
    WwanStructDeviceServiceGuid,
    WwanStructDeviceServiceCommandId,
    WwanStructCellularClass
} WWAN_STRUCT_TYPE, *PWWAN_STRUCT_TYPE;

typedef struct _WWAN_LIST_HEADER
{
    WWAN_STRUCT_TYPE ElementType;
    ULONG ElementCount;
} WWAN_LIST_HEADER, *PWWAN_LIST_HEADER;

typedef struct _WWAN_DRIVER_CAPS
{
    ULONG ulMajorVersion;
    ULONG ulMinorVersion;
    ULONG ulDriverCaps;
} WWAN_DRIVER_CAPS, *PWWAN_DRIVER_CAPS;

typedef enum _WWAN_DEVICE_TYPE
{
    WwanDeviceTypeUnknown = 0,
    WwanDeviceTypeEmbedded,
    WwanDeviceTypeRemovable,
    WwanDeviceTypeRemote,
    WwanDeviceTypeMax
} WWAN_DEVICE_TYPE, *PWWAN_DEVICE_TYPE;

typedef enum _WWAN_CELLULAR_CLASS
{
    WwanCellularClassUnknown = 0,
    WwanCellularClassGsm,
    WwanCellularClassCdma,
    WwanCellularClassMax
} WWAN_CELLULAR_CLASS, *PWWAN_CELLULAR_CLASS;

typedef enum _WWAN_VOICE_CLASS
{
    WwanVoiceClassUnknown = 0,
    WwanVoiceClassNoVoice,
    WwanVoiceClassSeparateVoiceData,
    WwanVoiceClassSimultaneousVoiceData,
    WwanVoiceClassMax
} WWAN_VOICE_CLASS, *PWWAN_VOICE_CLASS;

typedef enum _WWAN_SIM_CLASS
{
    WwanSimClassUnknown = 0,
    WwanSimClassSimLogical,
    WwanSimClassSimRemovable,
    WwanSimClassSimRemote,
    WwanSimClassMax
} WWAN_SIM_CLASS, *PWWAN_SIM_CLASS;

typedef struct _WWAN_DEVICE_CAPS
{
    WWAN_DEVICE_TYPE WwanDeviceType;
    WWAN_CELLULAR_CLASS WwanCellularClass;
    WWAN_VOICE_CLASS WwanVoiceClass;
    WWAN_SIM_CLASS WwanSimClass;
    ULONG WwanDataClass;
    WCHAR CustomDataClass[WWAN_CUSTOM_DATA_CLASS_LEN];
    ULONG WwanGsmBandClass;
    ULONG WwanCdmaBandClass;
    WCHAR CustomBandClass[WWAN_CUSTOM_BAND_CLASS_LEN];
    ULONG WwanSmsCaps;
    ULONG WwanControlCaps;
    WCHAR DeviceId[WWAN_DEVICEID_LEN];
    WCHAR Manufacturer[WWAN_MANUFACTURER_LEN];
    WCHAR Model[WWAN_MODEL_LEN];
    WCHAR FirmwareInfo[WWAN_FIRMWARE_LEN];
    ULONG MaxActivatedContexts;
    ULONG WwanAuthAlgoCaps;
    WWAN_LIST_HEADER CellularClassListHeader;
} WWAN_DEVICE_CAPS, *PWWAN_DEVICE_CAPS;

typedef enum _WWAN_READY_STATE
{
    WwanReadyStateOff = 0,
    WwanReadyStateInitialized,
    WwanReadyStateSimNotInserted,
    WwanReadyStateBadSim,
    WwanReadyStateFailure,
    WwanReadyStateNotActivated,
    WwanReadyStateDeviceLocked
} WWAN_READY_STATE, *PWWAN_READY_STATE;

typedef enum _WWAN_EMERGENCY_MODE
{
    WwanEmergencyModeOff = 0,
    WwanEmergencyModeOn,
    WwanEmergencyModeMax
} WWAN_EMERGENCY_MODE, *PWWAN_EMERGENCY_MODE;

typedef struct _WWAN_READY_INFO
{
    WWAN_READY_STATE ReadyState;
    WWAN_EMERGENCY_MODE EmergencyMode;
    WCHAR SubscriberId[WWAN_SUBSCRIBERID_LEN];
    WCHAR SimIccId[WWAN_SIMICCID_LEN];
    UCHAR CdmaShortMsgSize;
    WWAN_LIST_HEADER TNListHeader;
} WWAN_READY_INFO, *PWWAN_READY_INFO;

typedef enum _WWAN_RADIO
{
    WwanRadioOff = 0,
    WwanRadioOn
} WWAN_RADIO, *PWWAN_RADIO;

typedef struct _WWAN_RADIO_STATE
{
    WWAN_RADIO HwRadioState;
    WWAN_RADIO SwRadioState;
} WWAN_RADIO_STATE, *PWWAN_RADIO_STATE;

typedef enum _WWAN_PIN_TYPE
{
    WwanPinTypeNone = 0,
    WwanPinTypeCustom,
    WwanPinTypePin1,
    WwanPinTypePin2,
    WwanPinTypeDeviceSimPin,
    WwanPinTypeDeviceFirstSimPin,
    WwanPinTypeNetworkPin,
    WwanPinTypeNetworkSubsetPin,
    WwanPinTypeSvcProviderPin,
    WwanPinTypeCorporatePin,
    WwanPinTypeSubsidyLock,
    WwanPinTypePuk1,
    WwanPinTypePuk2,
    WwanPinTypeDeviceFirstSimPuk,
    WwanPinTypeNetworkPuk,
    WwanPinTypeNetworkSubsetPuk,
    WwanPinTypeSvcProviderPuk,
    WwanPinTypeCorporatePuk,
    WwanPinTypeNev,
    WwanPinTypeAdm,
    WwanPinTypeMax
} WWAN_PIN_TYPE, *PWWAN_PIN_TYPE;

typedef enum _WWAN_PIN_STATE
{
    WwanPinStateNone = 0,
    WwanPinStateEnter,
    WwanPinStateMax
} WWAN_PIN_STATE, *PWWAN_PIN_STATE;

typedef struct _WWAN_PIN_INFO
{
    WWAN_PIN_TYPE PinType;
    WWAN_PIN_STATE PinState;
    ULONG AttemptsRemaining;
} WWAN_PIN_INFO, *PWWAN_PIN_INFO;

typedef struct _WWAN_PROVIDER
{
    WCHAR ProviderId[WWAN_PROVIDERID_LEN];
    ULONG ProviderState;
    WCHAR ProviderName[WWAN_PROVIDERNAME_LEN];
    ULONG WwanDataClass;
} WWAN_PROVIDER, *PWWAN_PROVIDER;

typedef struct _WWAN_PROVIDER2
{
    WWAN_PROVIDER Provider;
    WWAN_CELLULAR_CLASS WwanCellularClass;
    ULONG Rssi;
    ULONG ErrorRate;
} WWAN_PROVIDER2, *PWWAN_PROVIDER2;

typedef enum _WWAN_REGISTER_ACTION
{
    WwanRegisterActionAutomatic = 0,
    WwanRegisterActionManual,
    WwanRegisterActionMax
} WWAN_REGISTER_ACTION, *PWWAN_REGISTER_ACTION;

typedef struct _WWAN_SET_REGISTER_STATE
{
    WCHAR ProviderId[WWAN_PROVIDERID_LEN];
    WWAN_REGISTER_ACTION RegisterAction;
    ULONG WwanDataClass;
} WWAN_SET_REGISTER_STATE, *PWWAN_SET_REGISTER_STATE;

typedef enum _WWAN_REGISTER_STATE
{
    WwanRegisterStateUnknown = 0,
    WwanRegisterStateDeregistered,
    WwanRegisterStateSearching,
    WwanRegisterStateHome,
    WwanRegisterStateRoaming,
    WwanRegisterStatePartner,
    WwanRegisterStateDenied,
    WwanRegisterStateMax
} WWAN_REGISTER_STATE, *PWWAN_REGISTER_STATE;

typedef enum _WWAN_REGISTER_MODE
{
    WwanRegisterModeUnknown = 0,
    WwanRegisterModeAutomatic,
    WwanRegisterModeManual,
    WwanRegisterModeMax
} WWAN_REGISTER_MODE, *PWWAN_REGISTER_MODE;

typedef struct _WWAN_REGISTRATION_STATE
{
    ULONG uNwError;
    WWAN_REGISTER_STATE RegisterState;
    WWAN_REGISTER_MODE RegisterMode;
    WCHAR ProviderId[WWAN_PROVIDERID_LEN];
    WCHAR ProviderName[WWAN_PROVIDERNAME_LEN];
    WCHAR RoamingText[WWAN_ROAMTEXT_LEN];
    ULONG WwanRegFlags;
    WWAN_CELLULAR_CLASS CurrentCellularClass;
} WWAN_REGISTRATION_STATE, *PWWAN_REGISTRATION_STATE;

typedef enum _WWAN_PACKET_SERVICE_ACTION
{
    WwanPacketServiceActionAttach = 0,
    WwanPacketServiceActionDetach
} WWAN_PACKET_SERVICE_ACTION, *PWWAN_PACKET_SERVICE_ACTION;

typedef enum _WWAN_PACKET_SERVICE_STATE
{
    WwanPacketServiceStateUnknown = 0,
    WwanPacketServiceStateAttaching,
    WwanPacketServiceStateAttached,
    WwanPacketServiceStateDetaching,
    WwanPacketServiceStateDetached
} WWAN_PACKET_SERVICE_STATE, *PWWAN_PACKET_SERVICE_STATE;

typedef struct _WWAN_PACKET_SERVICE
{
    ULONG uNwError;
    WWAN_PACKET_SERVICE_STATE PacketServiceState;
    ULONG AvailableDataClass;
    ULONG CurrentDataClass;
} WWAN_PACKET_SERVICE, *PWWAN_PACKET_SERVICE;

typedef struct _WWAN_SIGNAL_STATE
{
    ULONG Rssi;
    ULONG ErrorRate;
    ULONG RssiInterval;
    ULONG RssiThreshold;
} WWAN_SIGNAL_STATE, *PWWAN_SIGNAL_STATE;

typedef struct _WWAN_SET_SIGNAL_INDICATION
{
    ULONG RssiInterval;
    ULONG RssiThreshold;
} WWAN_SET_SIGNAL_INDICATION, *PWWAN_SET_SIGNAL_INDICATION;

typedef enum _WWAN_ACTIVATION_COMMAND
{
    WwanActivationCommandDeactivate = 0,
    WwanActivationCommandActivate,
    WwanActivationCommandCancel,
    WwanActivationCommandMax
} WWAN_ACTIVATION_COMMAND, *PWWAN_ACTIVATION_COMMAND;

typedef enum _WWAN_COMPRESSION
{
    WwanCompressionNone = 0,
    WwanCompressionEnable,
    WwanCompressionMax
} WWAN_COMPRESSION, *PWWAN_COMPRESSION;

typedef enum _WWAN_AUTH_PROTOCOL
{
    WwanAuthProtocolNone = 0,
    WwanAuthProtocolPap,
    WwanAuthProtocolChap,
    WwanAuthProtocolMsChapV2
} WWAN_AUTH_PROTOCOL, *PWWAN_AUTH_PROTOCOL;

typedef enum _WWAN_IP_TYPE
{
    WwanIPTypeDefault = 0,
    WwanIPTypeIPv4,
    WwanIPTypeIPv6,
    WwanIPTypeIpv4v6
} WWAN_IP_TYPE, *PWWAN_IP_TYPE;

typedef struct _WWAN_SET_CONTEXT_STATE
{
    ULONG ConnectionId;
    WWAN_ACTIVATION_COMMAND ActivationCommand;
    WCHAR AccessString[WWAN_ACCESSSTRING_LEN];
    WCHAR UserName[WWAN_USERNAME_LEN];
    WCHAR Password[WWAN_PASSWORD_LEN];
    WWAN_COMPRESSION Compression;
    WWAN_AUTH_PROTOCOL AuthType;
    WWAN_IP_TYPE IPType;
} WWAN_SET_CONTEXT_STATE, *PWWAN_SET_CONTEXT_STATE;

typedef enum _WWAN_ACTIVATION_STATE
{
    WwanActivationStateUnknown = 0,
    WwanActivationStateActivated,
    WwanActivationStateActivating,
    WwanActivationStateDeactivated,
    WwanActivationStateDeactivating,
    WwanActivationStateMax
} WWAN_ACTIVATION_STATE, *PWWAN_ACTIVATION_STATE;

typedef enum _WWAN_VOICE_CALL_STATE
{
    WwanVoiceCallStateNone = 0,
    WwanVoiceCallStateInProgress,
    WwanVoiceCallStateHangUp,
    WwanVoiceCallStateMaximum
} WWAN_VOICE_CALL_STATE, *PWWAN_VOICE_CALL_STATE;

typedef struct _WWAN_CONTEXT_STATE
{
    ULONG uNwError;
    ULONG ConnectionId;
    WWAN_ACTIVATION_STATE ActivationState;
    WWAN_VOICE_CALL_STATE VoiceCallState;
    WWAN_IP_TYPE IPType;
} WWAN_CONTEXT_STATE, *PWWAN_CONTEXT_STATE;
