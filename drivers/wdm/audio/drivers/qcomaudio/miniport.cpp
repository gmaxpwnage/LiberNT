/*
 * PROJECT:     LiberNT Qualcomm Loudspeaker Audio Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the audio stack sees: a loudspeaker with volume and mute, and its stream
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomaudio.h"

#define QCA_WAVE_STREAM_PIN         0
#define QCA_WAVE_BRIDGE_PIN         1
#define QCA_TOPOLOGY_WAVE_PIN       0
#define QCA_TOPOLOGY_SPEAKER_PIN    1
#define QCA_VOLUME_NODE             0
#define QCA_MUTE_NODE               1
/* What the audio processor holds before it plays, in units of 100 ns */
#define QCA_LATENCY                 (10000000UL / QCAUDIO_SAMPLE_RATE * QCAUDIO_PERIOD_SAMPLES * QCAUDIO_PERIODS_AHEAD)

extern "C"
void
__cxa_pure_virtual(void)
{
    ASSERT(FALSE);
}

PVOID
__cdecl
operator new(
    size_t Size,
    POOL_TYPE Pool) noexcept
{
    return ExAllocatePoolWithTag(Pool, Size, QCA_TAG);
}

void
__cdecl
operator delete(
    PVOID Object)
{
    ExFreePoolWithTag(Object, QCA_TAG);
}

void
__cdecl
operator delete(
    PVOID Object,
    UINT_PTR)
{
    ExFreePoolWithTag(Object, QCA_TAG);
}

/* Counts references, and answers for one interface with its parent */
template <typename Interface>
class CObject : public Interface
{
  public:
    STDMETHODIMP
    QueryInterface(
        REFIID Id,
        PVOID *Object)
    {
        if (!Object)
            return STATUS_INVALID_PARAMETER;
        *Object = NULL;
        if (!IsEqualGUIDAligned(Id, IID_IUnknown) && !IsEqualGUIDAligned(Id, *m_Parent) && !IsEqualGUIDAligned(Id, *m_Own))
            return STATUS_NOINTERFACE;
        *Object = static_cast<Interface *>(this);
        AddRef();
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(ULONG)
    AddRef()
    {
        return InterlockedIncrement(&m_References);
    }

    STDMETHODIMP_(ULONG)
    Release()
    {
        ULONG Left = InterlockedDecrement(&m_References);

        if (!Left)
            delete this;
        return Left;
    }

  protected:
    CObject(
        PQCA_DEVICE Device,
        const GUID *Parent,
        const GUID *Own) : m_Device(Device), m_References(1), m_Parent(Parent), m_Own(Own)
    {
        QcaReference(Device);
    }

    virtual
    ~CObject()
    {
        QcaDereference(m_Device);
    }

    PQCA_DEVICE m_Device;

  private:
    volatile LONG m_References;
    const GUID *m_Parent;
    const GUID *m_Own;
};

class CTopology : public CObject<IMiniportTopology>
{
  public:
    CTopology(PQCA_DEVICE Device) : CObject(Device, &IID_IMiniport, &IID_IMiniportTopology) { }
    IMP_IMiniportTopology;

    PQCA_DEVICE
    Device()
    {
        return m_Device;
    }
};

class CWave : public CObject<IMiniportWaveRT>
{
  public:
    CWave(PQCA_DEVICE Device) : CObject(Device, &IID_IMiniport, &IID_IMiniportWaveRT) { }
    IMP_IMiniportWaveRT;
};

class CStream : public CObject<IMiniportWaveRTStreamNotification>
{
  public:
    CStream(PQCA_DEVICE Device, ULONG SampleBits) :
        CObject(Device, &IID_IMiniportWaveRTStream, &IID_IMiniportWaveRTStreamNotification), m_SampleBits(SampleBits) { }
    IMP_IMiniportWaveRTStream;
    IMP_IMiniportWaveRTStreamNotification;

  protected:
    virtual ~CStream();

  private:
    ULONG m_SampleBits;
};

static KSDATARANGE_AUDIO QcaSampleRange =
{
    { { sizeof(KSDATARANGE_AUDIO), 0, 0, 0, { STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO) }, { STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM) },
        { STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) } } },
    QCA_CHANNELS, 16, 32, QCAUDIO_SAMPLE_RATE, QCAUDIO_SAMPLE_RATE
};

static KSDATARANGE QcaBridgeRange =
{
    { sizeof(KSDATARANGE), 0, 0, 0, { STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO) }, { STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG) },
      { STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE) } }
};

static PKSDATARANGE QcaSampleRanges[] = { &QcaSampleRange.DataRange };
static PKSDATARANGE QcaBridgeRanges[] = { &QcaBridgeRange };

static PCPIN_DESCRIPTOR QcaWavePins[] =
{
    { 1, 1, 0, NULL, { 0, NULL, 0, NULL, RTL_NUMBER_OF(QcaSampleRanges), QcaSampleRanges, KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_SINK, &KSCATEGORY_AUDIO, NULL, { 0 } } },
    { 0, 0, 0, NULL, { 0, NULL, 0, NULL, RTL_NUMBER_OF(QcaBridgeRanges), QcaBridgeRanges, KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, NULL, { 0 } } },
};

static PCPIN_DESCRIPTOR QcaTopologyPins[] =
{
    { 0, 0, 0, NULL, { 0, NULL, 0, NULL, RTL_NUMBER_OF(QcaBridgeRanges), QcaBridgeRanges, KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, NULL, { 0 } } },
    { 0, 0, 0, NULL, { 0, NULL, 0, NULL, RTL_NUMBER_OF(QcaBridgeRanges), QcaBridgeRanges, KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE, &KSNODETYPE_SPEAKER, NULL, { 0 } } },
};

static
PQCA_DEVICE
QcaRequestDevice(
    _In_ PPCPROPERTY_REQUEST Request)
{
    return static_cast<CTopology *>(reinterpret_cast<PMINIPORTTOPOLOGY>(Request->MajorTarget))->Device();
}

static
NTSTATUS
QcaReturnSize(
    _Inout_ PPCPROPERTY_REQUEST Request,
    _In_ ULONG Size)
{
    BOOLEAN Asks = !Request->ValueSize;

    Request->ValueSize = Size;
    return Asks ? STATUS_BUFFER_OVERFLOW : STATUS_BUFFER_TOO_SMALL;
}

/* Says what a property can do, and for each channel which values it takes */
static
NTSTATUS
QcaDescribe(
    _Inout_ PPCPROPERTY_REQUEST Request,
    _In_ ULONG Access,
    _In_ ULONG Type,
    _In_ ULONG Channels,
    _In_ LONG Lowest,
    _In_ LONG Highest,
    _In_ LONG Step)
{
    ULONG Size = sizeof(KSPROPERTY_DESCRIPTION) + (Channels ? sizeof(KSPROPERTY_MEMBERSHEADER) + Channels * sizeof(KSPROPERTY_STEPPING_LONG) : 0);
    PKSPROPERTY_DESCRIPTION Description = static_cast<PKSPROPERTY_DESCRIPTION>(Request->Value);
    PKSPROPERTY_MEMBERSHEADER Members;
    PKSPROPERTY_STEPPING_LONG Range;

    if (Request->ValueSize < sizeof(ULONG))
        return QcaReturnSize(Request, Size);
    if (Request->ValueSize < sizeof(*Description))
    {
        *static_cast<PULONG>(Request->Value) = Access;
        Request->ValueSize = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    RtlZeroMemory(Description, sizeof(*Description));
    Description->AccessFlags = Access;
    Description->DescriptionSize = Size;
    if (Type != VT_ILLEGAL)
    {
        Description->PropTypeSet.Set = KSPROPTYPESETID_General;
        Description->PropTypeSet.Id = Type;
    }
    Description->MembersListCount = Channels ? 1 : 0;
    if (!Channels || Request->ValueSize < Size)
    {
        Request->ValueSize = sizeof(*Description);
        return STATUS_SUCCESS;
    }
    Members = reinterpret_cast<PKSPROPERTY_MEMBERSHEADER>(Description + 1);
    Members->MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
    Members->MembersSize = sizeof(KSPROPERTY_STEPPING_LONG);
    Members->MembersCount = Channels;
    Members->Flags = KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL;
    Range = reinterpret_cast<PKSPROPERTY_STEPPING_LONG>(Members + 1);
    for (; Channels; --Channels, ++Range)
    {
        Range->SteppingDelta = Step;
        Range->Reserved = 0;
        Range->Bounds.SignedMinimum = Lowest;
        Range->Bounds.SignedMaximum = Highest;
    }
    Request->ValueSize = Size;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
QcaVolumeProperty(
    _In_ PPCPROPERTY_REQUEST Request)
{
    PQCA_DEVICE Device;
    ULONG Channel;

    PAGED_CODE();
    if (Request->Node != QCA_VOLUME_NODE || !Request->MajorTarget)
        return STATUS_INVALID_PARAMETER;
    if (Request->Verb & KSPROPERTY_TYPE_BASICSUPPORT)
    {
        return QcaDescribe(Request, KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET, VT_I4, QCA_CHANNELS,
                           QCA_VOLUME_MINIMUM, QCA_VOLUME_MAXIMUM, QCA_VOLUME_STEP);
    }
    if (Request->ValueSize < sizeof(LONG))
        return QcaReturnSize(Request, sizeof(LONG));
    if (Request->InstanceSize < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;
    Device = QcaRequestDevice(Request);
    Channel = *static_cast<PULONG>(Request->Instance);
    if (Request->Verb & KSPROPERTY_TYPE_GET)
    {
        if (Channel >= QCA_CHANNELS)
            return STATUS_INVALID_PARAMETER;
        *static_cast<PLONG>(Request->Value) = QcaGetVolume(Device, Channel);
        Request->ValueSize = sizeof(LONG);
        return STATUS_SUCCESS;
    }
    /* -1 stands for all channels */
    if (Channel >= QCA_CHANNELS && Channel != MAXULONG)
        return STATUS_INVALID_PARAMETER;
    for (ULONG Index = 0; Index < QCA_CHANNELS; ++Index)
    {
        if (Channel == MAXULONG || Index == Channel)
            QcaSetVolume(Device, Index, *static_cast<PLONG>(Request->Value));
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
QcaMuteProperty(
    _In_ PPCPROPERTY_REQUEST Request)
{
    PQCA_DEVICE Device;

    PAGED_CODE();
    if (Request->Node != QCA_MUTE_NODE || !Request->MajorTarget)
        return STATUS_INVALID_PARAMETER;
    if (Request->Verb & KSPROPERTY_TYPE_BASICSUPPORT)
        return QcaDescribe(Request, KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET, VT_BOOL, QCA_CHANNELS, FALSE, TRUE, 1);
    if (Request->ValueSize < sizeof(BOOL))
        return QcaReturnSize(Request, sizeof(BOOL));
    Device = QcaRequestDevice(Request);
    if (Request->Verb & KSPROPERTY_TYPE_GET)
    {
        *static_cast<PBOOL>(Request->Value) = Device->Mute;
        Request->ValueSize = sizeof(BOOL);
        return STATUS_SUCCESS;
    }
    QcaSetMute(Device, *static_cast<PBOOL>(Request->Value) != FALSE);
    return STATUS_SUCCESS;
}

/* The loudspeaker is a part of the phone and always there */
static
NTSTATUS
NTAPI
QcaJackProperty(
    _In_ PPCPROPERTY_REQUEST Request)
{
    PKSMULTIPLE_ITEM List;
    PKSJACK_DESCRIPTION Jack;
    ULONG Pin, Size;

    PAGED_CODE();
    if (Request->Verb & KSPROPERTY_TYPE_BASICSUPPORT)
        return QcaDescribe(Request, KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_GET, VT_ILLEGAL, 0, 0, 0, 0);
    if (Request->InstanceSize < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;
    Pin = *static_cast<PULONG>(Request->Instance);
    if (Pin >= RTL_NUMBER_OF(QcaTopologyPins))
        return STATUS_INVALID_PARAMETER;
    Size = sizeof(*List) + (Pin == QCA_TOPOLOGY_SPEAKER_PIN ? sizeof(*Jack) : 0);
    if (Request->ValueSize < Size)
        return QcaReturnSize(Request, Size);
    List = static_cast<PKSMULTIPLE_ITEM>(Request->Value);
    List->Size = Size;
    List->Count = Pin == QCA_TOPOLOGY_SPEAKER_PIN;
    Request->ValueSize = Size;
    if (!List->Count)
        return STATUS_SUCCESS;
    Jack = reinterpret_cast<PKSJACK_DESCRIPTION>(List + 1);
    RtlZeroMemory(Jack, sizeof(*Jack));
    Jack->ChannelMapping = KSAUDIO_SPEAKER_STEREO;
    Jack->ConnectionType = eConnTypeUnknown;
    Jack->GeoLocation = eGeoLocBottom;
    Jack->GenLocation = eGenLocPrimaryBox;
    Jack->PortConnection = ePortConnIntegratedDevice;
    Jack->IsConnected = TRUE;
    return STATUS_SUCCESS;
}

static PCPROPERTY_ITEM QcaVolumeProperties[] =
{
    { &KSPROPSETID_Audio, KSPROPERTY_AUDIO_VOLUMELEVEL, KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT, QcaVolumeProperty }
};
static PCPROPERTY_ITEM QcaMuteProperties[] =
{
    { &KSPROPSETID_Audio, KSPROPERTY_AUDIO_MUTE, KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT, QcaMuteProperty }
};
static PCPROPERTY_ITEM QcaJackProperties[] =
{
    { &KSPROPSETID_Jack, KSPROPERTY_JACK_DESCRIPTION, KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT, QcaJackProperty }
};
DEFINE_PCAUTOMATION_TABLE_PROP(QcaVolumeAutomation, QcaVolumeProperties);
DEFINE_PCAUTOMATION_TABLE_PROP(QcaMuteAutomation, QcaMuteProperties);
DEFINE_PCAUTOMATION_TABLE_PROP(QcaJackAutomation, QcaJackProperties);

static PCNODE_DESCRIPTOR QcaWaveNodes[] = { { 0, NULL, &KSNODETYPE_DAC, NULL } };
static PCNODE_DESCRIPTOR QcaTopologyNodes[] =
{
    { 0, &QcaVolumeAutomation, &KSNODETYPE_VOLUME, &KSAUDFNAME_MASTER_VOLUME },
    { 0, &QcaMuteAutomation, &KSNODETYPE_MUTE, &KSAUDFNAME_MASTER_MUTE },
};

/* A node takes its data at pin 1 and gives it at pin 0 */
static PCCONNECTION_DESCRIPTOR QcaWaveConnections[] =
{
    { PCFILTER_NODE, QCA_WAVE_STREAM_PIN, 0, 1 },
    { 0, 0, PCFILTER_NODE, QCA_WAVE_BRIDGE_PIN },
};
static PCCONNECTION_DESCRIPTOR QcaTopologyConnections[] =
{
    { PCFILTER_NODE, QCA_TOPOLOGY_WAVE_PIN, QCA_VOLUME_NODE, 1 },
    { QCA_VOLUME_NODE, 0, QCA_MUTE_NODE, 1 },
    { QCA_MUTE_NODE, 0, PCFILTER_NODE, QCA_TOPOLOGY_SPEAKER_PIN },
};

static PCFILTER_DESCRIPTOR QcaWaveFilter =
{
    0, NULL, sizeof(PCPIN_DESCRIPTOR), RTL_NUMBER_OF(QcaWavePins), QcaWavePins, sizeof(PCNODE_DESCRIPTOR), RTL_NUMBER_OF(QcaWaveNodes),
    QcaWaveNodes, RTL_NUMBER_OF(QcaWaveConnections), QcaWaveConnections, 0, NULL
};
static PCFILTER_DESCRIPTOR QcaTopologyFilter =
{
    0, &QcaJackAutomation, sizeof(PCPIN_DESCRIPTOR), RTL_NUMBER_OF(QcaTopologyPins), QcaTopologyPins, sizeof(PCNODE_DESCRIPTOR),
    RTL_NUMBER_OF(QcaTopologyNodes), QcaTopologyNodes, RTL_NUMBER_OF(QcaTopologyConnections), QcaTopologyConnections, 0, NULL
};

/* Returns 0 for a format that the loudspeaker does not take */
static
ULONG
QcaFormatBits(
    _In_ PKSDATAFORMAT DataFormat)
{
    const WAVEFORMATEXTENSIBLE *Extended;
    const WAVEFORMATEX *Format;
    ULONG Bits, Valid;

    if (DataFormat->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX) || !IsEqualGUIDAligned(DataFormat->MajorFormat, KSDATAFORMAT_TYPE_AUDIO) ||
        !IsEqualGUIDAligned(DataFormat->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) ||
        !IsEqualGUIDAligned(DataFormat->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX))
    {
        return 0;
    }
    Format = &reinterpret_cast<PKSDATAFORMAT_WAVEFORMATEX>(DataFormat)->WaveFormatEx;
    Bits = Valid = Format->wBitsPerSample;
    if (Format->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
    {
        if (DataFormat->FormatSize < sizeof(KSDATAFORMAT) + sizeof(*Extended) || Format->cbSize < sizeof(*Extended) - sizeof(*Format))
            return 0;
        Extended = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(Format);
        if (!IsEqualGUIDAligned(Extended->SubFormat, KSDATAFORMAT_SUBTYPE_PCM))
            return 0;
        Valid = Extended->Samples.wValidBitsPerSample;
    }
    else if (Format->wFormatTag != WAVE_FORMAT_PCM)
    {
        return 0;
    }
    if (!(Bits == 16 && Valid == 16) && !(Bits == 32 && (Valid == 24 || Valid == 32)))
        return 0;
    if (Format->nChannels != QCA_CHANNELS || Format->nSamplesPerSec != QCAUDIO_SAMPLE_RATE || Format->nBlockAlign != QCA_CHANNELS * Bits / 8)
        return 0;
    return Bits;
}

STDMETHODIMP_(NTSTATUS)
CTopology::GetDescription(
    PPCFILTER_DESCRIPTOR *Description)
{
    *Description = &QcaTopologyFilter;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CTopology::DataRangeIntersection(
    ULONG,
    PKSDATARANGE,
    PKSDATARANGE,
    ULONG,
    PVOID,
    PULONG)
{
    return STATUS_NOT_IMPLEMENTED;
}

STDMETHODIMP_(NTSTATUS)
CTopology::Init(
    PUNKNOWN,
    PRESOURCELIST,
    PPORTTOPOLOGY)
{
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CWave::GetDescription(
    PPCFILTER_DESCRIPTOR *Description)
{
    *Description = &QcaWaveFilter;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CWave::DataRangeIntersection(
    ULONG Pin,
    PKSDATARANGE Wanted,
    PKSDATARANGE,
    ULONG Length,
    PVOID Result,
    PULONG ResultLength)
{
    PKSDATARANGE_AUDIO Range = reinterpret_cast<PKSDATARANGE_AUDIO>(Wanted);
    PKSDATAFORMAT_WAVEFORMATEX Format = static_cast<PKSDATAFORMAT_WAVEFORMATEX>(Result);
    ULONG Bits;

    if (Pin != QCA_WAVE_STREAM_PIN || Wanted->FormatSize < sizeof(KSDATARANGE_AUDIO) ||
        !IsEqualGUIDAligned(Wanted->MajorFormat, KSDATAFORMAT_TYPE_AUDIO) || !IsEqualGUIDAligned(Wanted->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) ||
        !IsEqualGUIDAligned(Wanted->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) || Range->MaximumChannels < QCA_CHANNELS ||
        Range->MinimumSampleFrequency > QCAUDIO_SAMPLE_RATE || Range->MaximumSampleFrequency < QCAUDIO_SAMPLE_RATE)
    {
        return STATUS_NO_MATCH;
    }
    if (Range->MinimumBitsPerSample <= 16 && Range->MaximumBitsPerSample >= 16)
        Bits = 16;
    else if (Range->MinimumBitsPerSample <= 32 && Range->MaximumBitsPerSample >= 32)
        Bits = 32;
    else
        return STATUS_NO_MATCH;
    *ResultLength = sizeof(*Format);
    if (!Length)
        return STATUS_BUFFER_OVERFLOW;
    if (Length < sizeof(*Format))
        return STATUS_BUFFER_TOO_SMALL;
    RtlZeroMemory(Format, sizeof(*Format));
    Format->DataFormat.FormatSize = sizeof(*Format);
    Format->DataFormat.SampleSize = QCA_CHANNELS * Bits / 8;
    Format->DataFormat.MajorFormat = KSDATAFORMAT_TYPE_AUDIO;
    Format->DataFormat.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
    Format->DataFormat.Specifier = KSDATAFORMAT_SPECIFIER_WAVEFORMATEX;
    Format->WaveFormatEx.wFormatTag = WAVE_FORMAT_PCM;
    Format->WaveFormatEx.nChannels = QCA_CHANNELS;
    Format->WaveFormatEx.nSamplesPerSec = QCAUDIO_SAMPLE_RATE;
    Format->WaveFormatEx.wBitsPerSample = static_cast<WORD>(Bits);
    Format->WaveFormatEx.nBlockAlign = static_cast<WORD>(QCA_CHANNELS * Bits / 8);
    Format->WaveFormatEx.nAvgBytesPerSec = QCAUDIO_SAMPLE_RATE * QCA_CHANNELS * Bits / 8;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CWave::Init(
    PUNKNOWN,
    PRESOURCELIST,
    PPORTWAVERT)
{
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CWave::NewStream(
    PMINIPORTWAVERTSTREAM *Stream,
    PPORTWAVERTSTREAM,
    ULONG Pin,
    BOOLEAN Capture,
    PKSDATAFORMAT DataFormat)
{
    ULONG Bits = QcaFormatBits(DataFormat);
    CStream *Object;

    PAGED_CODE();
    if (Pin != QCA_WAVE_STREAM_PIN || Capture || !Bits)
        return STATUS_NOT_SUPPORTED;
    if (InterlockedCompareExchange(&m_Device->StreamOpen, TRUE, FALSE))
        return STATUS_DEVICE_BUSY;
    Object = new(NonPagedPool) CStream(m_Device, Bits);
    if (!Object)
    {
        InterlockedExchange(&m_Device->StreamOpen, FALSE);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *Stream = Object;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CWave::GetDeviceDescription(
    PDEVICE_DESCRIPTION Description)
{
    RtlZeroMemory(Description, sizeof(*Description));
    Description->Version = DEVICE_DESCRIPTION_VERSION1;
    Description->Master = TRUE;
    Description->ScatterGather = TRUE;
    Description->Dma64BitAddresses = TRUE;
    Description->InterfaceType = Internal;
    Description->MaximumLength = QCA_BUFFER_MAXIMUM;
    return STATUS_SUCCESS;
}

CStream::~CStream()
{
    QcaSetState(m_Device, KSSTATE_STOP);
    QcaFreeBuffer(m_Device);
    InterlockedExchange(&m_Device->StreamOpen, FALSE);
}

STDMETHODIMP_(NTSTATUS)
CStream::SetFormat(
    PKSDATAFORMAT DataFormat)
{
    ULONG Bits = QcaFormatBits(DataFormat);

    if (!Bits)
        return STATUS_NOT_SUPPORTED;
    if (m_Device->Mdl && Bits != m_SampleBits)
        return STATUS_INVALID_DEVICE_STATE;
    m_SampleBits = Bits;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CStream::SetState(
    KSSTATE State)
{
    return QcaSetState(m_Device, State);
}

STDMETHODIMP_(NTSTATUS)
CStream::GetPosition(
    PKSAUDIO_POSITION Position)
{
    QcaGetPosition(m_Device, Position);
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CStream::AllocateAudioBuffer(
    ULONG RequestedSize,
    PMDL *Mdl,
    ULONG *ActualSize,
    ULONG *Offset,
    MEMORY_CACHING_TYPE *CacheType)
{
    return AllocateBufferWithNotification(1, RequestedSize, Mdl, ActualSize, Offset, CacheType);
}

STDMETHODIMP_(VOID)
CStream::FreeAudioBuffer(
    PMDL,
    ULONG)
{
    QcaFreeBuffer(m_Device);
}

STDMETHODIMP_(NTSTATUS)
CStream::AllocateBufferWithNotification(
    ULONG Notifications,
    ULONG RequestedSize,
    PMDL *Mdl,
    ULONG *ActualSize,
    ULONG *Offset,
    MEMORY_CACHING_TYPE *CacheType)
{
    *Offset = 0;
    *CacheType = MmCached;
    return QcaAllocateBuffer(m_Device, m_SampleBits, Notifications, RequestedSize, Mdl, ActualSize);
}

STDMETHODIMP_(VOID)
CStream::FreeBufferWithNotification(
    PMDL,
    ULONG)
{
    QcaFreeBuffer(m_Device);
}

STDMETHODIMP_(NTSTATUS)
CStream::RegisterNotificationEvent(
    PKEVENT Event)
{
    return QcaRegisterEvent(m_Device, Event, TRUE);
}

STDMETHODIMP_(NTSTATUS)
CStream::UnregisterNotificationEvent(
    PKEVENT Event)
{
    return QcaRegisterEvent(m_Device, Event, FALSE);
}

STDMETHODIMP_(VOID)
CStream::GetHWLatency(
    KSRTAUDIO_HWLATENCY *Latency)
{
    Latency->FifoSize = 0;
    Latency->ChipsetDelay = QCA_LATENCY;
    Latency->CodecDelay = 0;
}

STDMETHODIMP_(NTSTATUS)
CStream::GetPositionRegister(
    KSRTAUDIO_HWREGISTER *)
{
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS)
CStream::GetClockRegister(
    KSRTAUDIO_HWREGISTER *)
{
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
QcaCreateTopology(
    _In_ PQCA_DEVICE Device,
    _Out_ PUNKNOWN *Miniport)
{
    CTopology *Object = new(NonPagedPool) CTopology(Device);

    *Miniport = Object;
    return Object ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS
QcaCreateWave(
    _In_ PQCA_DEVICE Device,
    _Out_ PUNKNOWN *Miniport)
{
    CWave *Object = new(NonPagedPool) CWave(Device);

    *Miniport = Object;
    return Object ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}
