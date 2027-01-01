/*
 * PROJECT:     LiberNT Qualcomm Venus Video Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Decoder sessions: one picture of the stream in, one linear picture out
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomvenus.h"

/* Commands */
#define COMMAND_OPEN                0x10007
#define COMMAND_CLOSE               0x10008
#define COMMAND_SET_PROPERTY        0x11001
#define COMMAND_SET_BUFFERS         0x11002
#define COMMAND_LOAD                0x211001
#define COMMAND_START               0x211002
#define COMMAND_STOP                0x211003
#define COMMAND_EMPTY               0x211004
#define COMMAND_FILL                0x211005
#define COMMAND_FLUSH               0x211008
#define COMMAND_GET_PROPERTY        0x211009
#define COMMAND_RELEASE_BUFFERS     0x21100b
#define COMMAND_RELEASE             0x21100c
#define COMMAND_CONTINUE            0x21100d
#define DOMAIN_DECODER              2
#define FLUSH_ALL                   0x1000004

/* Messages */
#define MESSAGE_OPENED              0x20006
#define MESSAGE_CLOSED              0x20007
#define MESSAGE_EVENT               0x21001
#define MESSAGE_LOADED              0x221001
#define MESSAGE_STARTED             0x221002
#define MESSAGE_STOPPED             0x221003
#define MESSAGE_FLUSHED             0x221006
#define MESSAGE_EMPTIED             0x221007
#define MESSAGE_FILLED              0x221008
#define MESSAGE_PROPERTY            0x221009
#define MESSAGE_RELEASED            0x22100a
#define MESSAGE_BUFFERS_RELEASED    0x22100c
#define EVENT_SESSION_ERROR         2
#define EVENT_STREAM_CHANGED        0x1000003
#define CHANGE_FITS                 0x1000001
#define CHANGE_FIRST_PROPERTY       6

/* Properties */
#define PROPERTY_FRAME_SIZE         0x1001
#define PROPERTY_FORMAT             0x1003
#define PROPERTY_WORK_MODE          0x1015
#define PROPERTY_CODECS             0x2002
#define PROPERTY_ALIGNMENT          0x1005
#define PROPERTY_STREAMS            0x1003001
#define PROPERTY_CONCEAL            0x1003002
#define PROPERTY_PROFILE            0x1003007
#define PROPERTY_PROGRESSIVE        0x1003009
#define PROPERTY_BUFFER_COUNT       0x201001
#define PROPERTY_BUFFER_SIZE        0x20100c
#define PROPERTY_REQUIREMENTS       0x202001
#define PROPERTY_ORDER              0x1203005
#define ORDER_DECODE                0x1000002
#define FORMAT_NV12                 0x0002
#define FORMAT_NV12_COMPRESSED      0x8002
#define FORMAT_P010                 0x4003
#define FORMAT_TP10_COMPRESSED      0xc002
#define CONCEAL_BLACK_8             0x808010
#define CONCEAL_BLACK_10            0x20080040

/* Words of one entry of the buffer requirements */
#define REQUIREMENT_WORDS           8
#define REQUIREMENT_SIZE            1
#define REQUIREMENT_MINIMUM         3
#define REQUIREMENT_MINIMUM_HOST    4

#define FILLED_STREAM               3
#define FILLED_ERROR                5
#define FILLED_STAMP                7
#define FILLED_FLAGS                8
#define FILLED_LENGTH               13
#define FILLED_TAG                  21
#define FILLED_WORDS                25

/* The firmware asks for fewer than it needs for VP9 */
#define VENUS_VP9_REFERENCES        11
#define VENUS_REPLY_MILLISECONDS    1000
/* From the end of the input to the picture, which a damaged input may not have */
#define VENUS_PICTURE_MILLISECONDS  250

#define PAGE_ALIGN_UP(n)            (((n) + 0xfff) & ~0xfffUL)
#define ALIGN_TO(n, a)              (((n) + (a) - 1) & ~((ULONG)(a) - 1))

/* The kinds 4 to 8: two that keep their contents, and three working areas */
#define INTERNAL_FIRST_KIND         4
#define INTERNAL_IS_WORKING(k)      ((k) >= 6)

/* The tags of the reference buffers follow those of the pictures */
#define TAG_COUNT                   (VENUS_PICTURE_LIMIT + VENUS_REFERENCE_LIMIT)
C_ASSERT(TAG_COUNT <= 32);

/* A change comes with some properties of the new stream */
static
BOOLEAN
VenusIsInterlaced(
    _In_reads_(Words) const ULONG *Packet,
    _In_ ULONG Words)
{
    ULONG Index = CHANGE_FIRST_PROPERTY;

    while (Index + 1 < Words)
    {
        switch (Packet[Index])
        {
            case PROPERTY_PROGRESSIVE: return !Packet[Index + 1];
            case PROPERTY_FRAME_SIZE: Index += 4; break;
            case PROPERTY_ALIGNMENT: Index += 3; break;
            case PROPERTY_PROFILE: Index += 3; break;
            default: return FALSE;
        }
    }
    return FALSE;
}

VOID
VenusSessionMessage(
    _Inout_ PVENUS_SESSION Session,
    _In_reads_(Words) const ULONG *Packet,
    _In_ ULONG Words)
{
    ULONG Index, Kind, Error = Words > 3 ? Packet[3] : 0, Event = 0;

    switch (Packet[1])
    {
        case MESSAGE_OPENED: Event = VENUS_EVENT_INITIALIZED; break;
        case MESSAGE_CLOSED: Event = VENUS_EVENT_ENDED; break;
        case MESSAGE_LOADED: Event = VENUS_EVENT_LOADED; break;
        case MESSAGE_STARTED: Event = VENUS_EVENT_STARTED; break;
        case MESSAGE_STOPPED: Event = VENUS_EVENT_STOPPED; break;
        case MESSAGE_RELEASED: Event = VENUS_EVENT_RELEASED; break;
        case MESSAGE_BUFFERS_RELEASED: Event = VENUS_EVENT_BUFFERS_BACK; break;
        case MESSAGE_FLUSHED: Event = VENUS_EVENT_FLUSHED; break;
        case MESSAGE_EMPTIED: Event = VENUS_EVENT_INPUT; break;

        case MESSAGE_PROPERTY:
            Error = 0;
            if (Words < 5 || Packet[4] != PROPERTY_REQUIREMENTS)
                break;
            for (Index = 5; Index + REQUIREMENT_WORDS <= Words; Index += REQUIREMENT_WORDS)
            {
                Kind = Packet[Index];
                if (Kind >= VENUS_BUFFER_KINDS)
                    continue;
                Session->Requirements[Kind].Size = Packet[Index + REQUIREMENT_SIZE];
                Session->Requirements[Kind].Count = max(Packet[Index + REQUIREMENT_MINIMUM], Packet[Index + REQUIREMENT_MINIMUM_HOST]);
            }
            Event = VENUS_EVENT_REQUIREMENTS;
            break;

        case MESSAGE_FILLED:
            Error = 0;
            if (Words < FILLED_WORDS || Packet[FILLED_STREAM] != (Session->Fields ? 0 : 1))
                break;
            Error = Packet[FILLED_ERROR];
            if (Packet[FILLED_TAG] >= TAG_COUNT)
                break;
            /* Buffers also come back empty */
            if (!Packet[FILLED_LENGTH] || Packet[FILLED_STAMP] != Session->Stamp)
            {
                Session->Idle |= 1UL << Packet[FILLED_TAG];
                Error = 0;
                break;
            }
            Session->PictureFlags = Packet[FILLED_FLAGS];
            Session->PictureTag = Packet[FILLED_TAG];
            Event = VENUS_EVENT_PICTURE;
            break;

        case MESSAGE_EVENT:
            Error = 0;
            if (Packet[3] == EVENT_STREAM_CHANGED)
            {
                Session->ChangeFits = Words > 4 && Packet[4] == CHANGE_FITS;
                Session->Interlaced = VenusIsInterlaced(Packet, Words);
                Event = VENUS_EVENT_CHANGED;
            }
            else if (Packet[3] == EVENT_SESSION_ERROR)
            {
                Error = Words > 4 ? Packet[4] : MAXULONG;
                Event = VENUS_EVENT_FAILED;
            }
            break;

        default:
            DPRINT1("qcomvenus: session message %lx\n", Packet[1]);
            return;
    }
    if (Error)
    {
        DPRINT1("qcomvenus: session message %lx with error %lx\n", Packet[1], Error);
        Session->Error = Error;
        /* A damaged picture is no reason to end the session */
        if (Event != VENUS_EVENT_INPUT && Event != VENUS_EVENT_PICTURE)
            Event |= VENUS_EVENT_FAILED;
    }
    VenusTrace(Packet, Words);
    KeMemoryBarrier();
    Session->Events |= Event;
}

static
NTSTATUS
VenusAwait(
    _Inout_ PVENUS_SESSION Session,
    _In_ ULONG Events,
    _In_ ULONG Milliseconds)
{
    ULONG64 Start = VenusClock();

    while (!(Session->Events & (Events | VENUS_EVENT_FAILED)))
    {
        if (VenusClock() - Start > Milliseconds)
            return STATUS_IO_TIMEOUT;
        VenusPause(Session->Hardware, Session);
    }
    return Session->Events & VENUS_EVENT_FAILED ? STATUS_IO_DEVICE_ERROR : STATUS_SUCCESS;
}

/* The firmware answers every command, so silence means that it hangs */
static
NTSTATUS
VenusAwaitReply(
    _Inout_ PVENUS_SESSION Session,
    _In_ ULONG Event)
{
    NTSTATUS Status = VenusAwait(Session, Event, VENUS_REPLY_MILLISECONDS);

    if (Status == STATUS_IO_TIMEOUT)
    {
        DPRINT1("qcomvenus: no answer for %lx, events %lx\n", Event, Session->Events);
        VenusFail(Session->Hardware);
    }
    return Status;
}

static
VOID
VenusForget(
    _Inout_ PVENUS_SESSION Session,
    _In_ ULONG Events)
{
    VenusLock(Session->Hardware);
    Session->Events &= ~Events;
    VenusUnlock(Session->Hardware);
}

static
NTSTATUS
VenusCommand(
    _Inout_ PVENUS_SESSION Session,
    _In_ ULONG Command,
    _In_ ULONG Event)
{
    ULONG Packet[3] = { 0, Command, Session->Id };
    NTSTATUS Status;

    if (Event)
        VenusForget(Session, Event);
    Status = VenusSend(Session->Hardware, Packet, sizeof(Packet));
    return NT_SUCCESS(Status) && Event ? VenusAwaitReply(Session, Event) : Status;
}

static
VOID
VenusSetProperty(
    _Inout_ PVENUS_SESSION Session,
    _Inout_ PNTSTATUS Status,
    _In_ ULONG Property,
    _In_ ULONG Count,
    _In_ ULONG First,
    _In_ ULONG Second,
    _In_ ULONG Third)
{
    ULONG Packet[8] = { 0, COMMAND_SET_PROPERTY, Session->Id, 1, Property, First, Second, Third };

    ASSERT(Count >= 1 && Count <= 3);
    if (NT_SUCCESS(*Status))
        *Status = VenusSend(Session->Hardware, Packet, (5 + Count) * sizeof(ULONG));
}

static
NTSTATUS
VenusAskRequirements(
    _Inout_ PVENUS_SESSION Session)
{
    ULONG Packet[5] = { 0, COMMAND_GET_PROPERTY, Session->Id, 1, PROPERTY_REQUIREMENTS };
    NTSTATUS Status;

    VenusForget(Session, VENUS_EVENT_REQUIREMENTS);
    Status = VenusSend(Session->Hardware, Packet, sizeof(Packet));
    return NT_SUCCESS(Status) ? VenusAwaitReply(Session, VENUS_EVENT_REQUIREMENTS) : Status;
}

/* NV12 or P010, as the hardware writes it */
ULONG
VenusPicturePitch(
    _In_ ULONG Width,
    _In_ BOOLEAN TenBit)
{
    return ALIGN_TO(Width, 128) << (TenBit ? 1 : 0);
}

/* Of the brightness. The colour follows. */
ULONG
VenusPictureRows(
    _In_ ULONG Height)
{
    return ALIGN_TO(Height, 32);
}

ULONG
VenusPictureBytes(
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ BOOLEAN TenBit)
{
    return PAGE_ALIGN_UP(VenusPicturePitch(Width, TenBit) * (VenusPictureRows(Height) + ALIGN_TO((Height + 1) / 2, 16)));
}

/* One compressed field of an interlaced picture: header and data of the brightness, then of the colour */
ULONG
VenusFieldChromaOffset(
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    ULONG Rows = (Height + 1) / 2;

    return PAGE_ALIGN_UP(ALIGN_TO((Width + 31) / 32, 64) * ALIGN_TO((Rows + 7) / 8, 16)) +
           PAGE_ALIGN_UP(ALIGN_TO(Width, 128) * ALIGN_TO(Rows, 32));
}

ULONG
VenusFieldBytes(
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    ULONG Rows = ((Height + 1) / 2 + 1) / 2;

    return VenusFieldChromaOffset(Width, Height) +
           PAGE_ALIGN_UP(ALIGN_TO(((Width + 1) / 2 + 15) / 16, 64) * ALIGN_TO((Rows + 7) / 8, 16)) +
           PAGE_ALIGN_UP(ALIGN_TO(Width, 128) * ALIGN_TO(Rows, 32));
}

static
ULONG
VenusInputBytes(
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    ULONG Bytes = ALIGN_TO(Width, 32) * ALIGN_TO(Height, 32) * 3 / 2;

    return PAGE_ALIGN_UP(max(Bytes, 0x100000));
}

/* What the firmware needs for itself. The areas that keep their contents stay for the whole session. */
static
NTSTATUS
VenusSetInternal(
    _Inout_ PVENUS_SESSION Session,
    _In_ BOOLEAN WorkingOnly)
{
    ULONG Packet[9], Index, Kind, Size;
    PVENUS_MEMORY Memory;
    NTSTATUS Status = STATUS_SUCCESS;

    for (Index = 0; NT_SUCCESS(Status) && Index < VENUS_INTERNAL_COUNT; ++Index)
    {
        Kind = INTERNAL_FIRST_KIND + Index;
        Memory = &Session->Internal[Index];
        Size = Session->Requirements[Kind].Size;
        if (WorkingOnly && !INTERNAL_IS_WORKING(Kind))
            continue;
        Packet[2] = Session->Id;
        Packet[3] = Kind;
        Packet[5] = 0;
        Packet[7] = 1;
        if (Memory->Size)
        {
            Packet[1] = COMMAND_RELEASE_BUFFERS;
            Packet[4] = Memory->Size;
            Packet[6] = TRUE;
            Packet[8] = Memory->Address;
            VenusForget(Session, VENUS_EVENT_BUFFERS_BACK);
            Status = VenusSend(Session->Hardware, Packet, sizeof(Packet));
            if (NT_SUCCESS(Status))
                Status = VenusAwaitReply(Session, VENUS_EVENT_BUFFERS_BACK);
            if (!NT_SUCCESS(Status))
                break;
        }
        if (Memory->Size < Size)
        {
            VenusFree(Session->Hardware, Memory);
            Status = VenusAllocate(Session->Hardware, PAGE_ALIGN_UP(Size), VenusForFirmware, Memory);
        }
        if (!NT_SUCCESS(Status) || !Size)
            continue;
        Packet[1] = COMMAND_SET_BUFFERS;
        Packet[4] = Memory->Size;
        Packet[6] = Memory->Size;
        Packet[8] = Memory->Address;
        Status = VenusSend(Session->Hardware, Packet, sizeof(Packet));
    }
    return Status;
}

static
PVENUS_MEMORY
VenusTagged(
    _In_ PVENUS_SESSION Session,
    _In_ ULONG Tag)
{
    return Tag < VENUS_PICTURE_LIMIT ? &Session->Pictures[Tag] : &Session->References[Tag - VENUS_PICTURE_LIMIT];
}

static
NTSTATUS
VenusFill(
    _Inout_ PVENUS_SESSION Session,
    _In_ ULONG Tag)
{
    const VENUS_MEMORY *Memory = VenusTagged(Session, Tag);
    ULONG Packet[11] = { 0, COMMAND_FILL, Session->Id, Tag < VENUS_PICTURE_LIMIT ? 1 : 0, 0, Memory->Size, 0, Tag, Memory->Address, 0, 0 };

    return VenusSend(Session->Hardware, Packet, sizeof(Packet));
}

static
NTSTATUS
VenusFillAll(
    _Inout_ PVENUS_SESSION Session)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    VenusLock(Session->Hardware);
    Session->Idle = 0;
    VenusUnlock(Session->Hardware);
    for (Index = 0; NT_SUCCESS(Status) && Index < Session->ReferenceCount; ++Index)
        Status = VenusFill(Session, VENUS_PICTURE_LIMIT + Index);
    for (Index = 0; NT_SUCCESS(Status) && Index < Session->PictureCount; ++Index)
        Status = VenusFill(Session, Index);
    Session->Filled = TRUE;
    return Status;
}

/* Sizes and number of all buffers, as the firmware wants them for the stream that it knows at this time */
static
NTSTATUS
VenusSetOutput(
    _Inout_ PVENUS_SESSION Session)
{
    ULONG PictureBytes = VenusPictureBytes(Session->Width, Session->Height, Session->TenBit), ReferenceBytes, Announced, Index;
    PVENUS_MEMORY Memory;
    NTSTATUS Status = STATUS_SUCCESS;

    /* Interlaced pictures have no linear form: the firmware gives out its references, which it only reads from then on */
    Session->Fields = Session->Interlaced;

    VenusSetProperty(Session, &Status, PROPERTY_WORK_MODE, 1, Session->Width * Session->Height <= 1280 * 736 || Session->Codec == VENUS_CODEC_MPEG2 ? 1 : 2, 0, 0);
    VenusSetProperty(Session, &Status, PROPERTY_FORMAT, 2, VENUS_BUFFER_PICTURE, Session->TenBit ? FORMAT_P010 : FORMAT_NV12, 0);
    /* The compressed pictures stay with the firmware, which refers to them */
    VenusSetProperty(Session, &Status, PROPERTY_STREAMS, 2, VENUS_BUFFER_REFERENCE, Session->Fields, 0);
    VenusSetProperty(Session, &Status, PROPERTY_STREAMS, 2, VENUS_BUFFER_PICTURE, !Session->Fields, 0);
    VenusSetProperty(Session, &Status, PROPERTY_FORMAT, 2, VENUS_BUFFER_REFERENCE, Session->TenBit ? FORMAT_TP10_COMPRESSED : FORMAT_NV12_COMPRESSED, 0);
    if (!Session->Fields)
        VenusSetProperty(Session, &Status, PROPERTY_FRAME_SIZE, 3, VENUS_BUFFER_PICTURE, Session->Width, Session->Height);
    if (NT_SUCCESS(Status))
        Status = VenusAskRequirements(Session);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Session->Fields)
    {
        Index = 2 * VenusFieldBytes(Session->Width, Session->Height);
        if (Session->TenBit || Session->Requirements[VENUS_BUFFER_REFERENCE].Size != Index)
        {
            DPRINT1("qcomvenus: two fields need %lx bytes, not %lx\n", Session->Requirements[VENUS_BUFFER_REFERENCE].Size, Index);
            return STATUS_NOT_SUPPORTED;
        }
    }
    else if (Session->Requirements[VENUS_BUFFER_PICTURE].Size > PictureBytes)
    {
        DPRINT1("qcomvenus: a picture needs %lx bytes, not %lx\n", Session->Requirements[VENUS_BUFFER_PICTURE].Size, PictureBytes);
        return STATUS_NOT_SUPPORTED;
    }
    ReferenceBytes = PAGE_ALIGN_UP(Session->Requirements[VENUS_BUFFER_REFERENCE].Size);
    Session->ReferenceCount = Session->Requirements[VENUS_BUFFER_REFERENCE].Count;
    if (Session->Codec == VENUS_CODEC_VP9)
        Session->ReferenceCount = max(Session->ReferenceCount, VENUS_VP9_REFERENCES);
    /* The firmware stops when it hears of fewer than it asked for. It gets fewer, because every picture is read before the next one. */
    Announced = max(Session->Requirements[VENUS_BUFFER_PICTURE].Count, Session->ReferenceCount);
    Session->PictureCount = Session->Fields ? 0 : min(Announced, VENUS_PICTURE_LIMIT);
    Session->InputCount = max(Session->Requirements[VENUS_BUFFER_INPUT].Count, 1);
    if (!ReferenceBytes || !Session->ReferenceCount || Session->ReferenceCount > VENUS_REFERENCE_LIMIT)
        return STATUS_IO_DEVICE_ERROR;

    if (!Session->Fields)
        VenusSetProperty(Session, &Status, PROPERTY_BUFFER_SIZE, 2, VENUS_BUFFER_PICTURE, PictureBytes, 0);
    VenusSetProperty(Session, &Status, PROPERTY_BUFFER_SIZE, 2, VENUS_BUFFER_REFERENCE, ReferenceBytes, 0);
    VenusSetProperty(Session, &Status, PROPERTY_BUFFER_COUNT, 3, VENUS_BUFFER_INPUT, Session->InputCount, Session->InputCount);
    VenusSetProperty(Session, &Status, PROPERTY_BUFFER_COUNT, 3, VENUS_BUFFER_REFERENCE, Session->ReferenceCount, Session->ReferenceCount);
    if (!Session->Fields)
        VenusSetProperty(Session, &Status, PROPERTY_BUFFER_COUNT, 3, VENUS_BUFFER_PICTURE, Announced, Announced);
    for (Index = 0; NT_SUCCESS(Status) && Index < Session->PictureCount; ++Index)
    {
        if (Session->Pictures[Index].Size < PictureBytes)
        {
            VenusFree(Session->Hardware, &Session->Pictures[Index]);
            Status = VenusAllocate(Session->Hardware, PictureBytes, VenusForReading, &Session->Pictures[Index]);
        }
    }
    for (Index = 0; NT_SUCCESS(Status) && Index < Session->ReferenceCount; ++Index)
    {
        Memory = &Session->References[Index];
        if (Memory->Size < ReferenceBytes || (Session->Fields && !Memory->Data))
        {
            VenusFree(Session->Hardware, Memory);
            Status = VenusAllocate(Session->Hardware, ReferenceBytes, Session->Fields ? VenusForReading : VenusForFirmware, Memory);
        }
    }
    /* The counts can change what the firmware needs for itself */
    return NT_SUCCESS(Status) ? VenusAskRequirements(Session) : Status;
}

NTSTATUS
VenusOpenSession(
    _Inout_ PVENUS_HARDWARE Hardware,
    _Inout_ PVENUS_SESSION Session,
    _In_ ULONG Codec,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ BOOLEAN TenBit)
{
    ULONG Packet[5], Index;
    NTSTATUS Status;

    ASSERT(Width && Height && !Session->Open);
    Session->Hardware = Hardware;
    Session->Codec = Codec;
    Session->Width = Width;
    Session->Height = Height;
    Session->TenBit = TenBit;
    VenusLock(Hardware);
    for (Index = 0; Index < VENUS_SESSION_LIMIT && Hardware->Sessions[Index]; ++Index)
        ;
    if (Index < VENUS_SESSION_LIMIT)
    {
        Session->Id = Index + 1;
        Hardware->Sessions[Index] = Session;
    }
    VenusUnlock(Hardware);
    if (Index == VENUS_SESSION_LIMIT)
        return STATUS_INSUFFICIENT_RESOURCES;

    Session->Open = TRUE;
    Packet[1] = COMMAND_OPEN;
    Packet[2] = Session->Id;
    Packet[3] = DOMAIN_DECODER;
    Packet[4] = Codec;
    Status = VenusSend(Hardware, Packet, sizeof(Packet));
    if (NT_SUCCESS(Status))
        Status = VenusAwaitReply(Session, VENUS_EVENT_INITIALIZED);
    VenusSetProperty(Session, &Status, PROPERTY_FRAME_SIZE, 3, VENUS_BUFFER_INPUT, Width, Height);
    VenusSetProperty(Session, &Status, PROPERTY_ORDER, 1, ORDER_DECODE, 0, 0);
    VenusSetProperty(Session, &Status, PROPERTY_CONCEAL, 2, CONCEAL_BLACK_8, CONCEAL_BLACK_10, 0);
    /* TODO: share the load between both codecs when there are several large sessions */
    VenusSetProperty(Session, &Status, PROPERTY_CODECS, 1, 1, 0, 0);
    if (NT_SUCCESS(Status))
        Status = VenusSetOutput(Session);
    if (NT_SUCCESS(Status))
        Status = VenusAllocate(Hardware, max(VenusInputBytes(Width, Height), PAGE_ALIGN_UP(Session->Requirements[VENUS_BUFFER_INPUT].Size)), VenusForWriting, &Session->Input);
    if (NT_SUCCESS(Status))
        Status = VenusSetInternal(Session, FALSE);
    if (NT_SUCCESS(Status))
        Status = VenusCommand(Session, COMMAND_LOAD, VENUS_EVENT_LOADED);
    if (NT_SUCCESS(Status))
    {
        Session->Loaded = TRUE;
        Status = VenusCommand(Session, COMMAND_START, VENUS_EVENT_STARTED);
    }
    if (NT_SUCCESS(Status))
        Session->Started = TRUE;
    else
        VenusCloseSession(Session);
    return Status;
}

/* The firmware read the headers of a new stream and waits */
static
NTSTATUS
VenusFollowChange(
    _Inout_ PVENUS_SESSION Session)
{
    ULONG Packet[4] = { 0, COMMAND_FLUSH, Session->Id, FLUSH_ALL };
    NTSTATUS Status;

    VenusForget(Session, VENUS_EVENT_CHANGED);
    if (Session->ChangeFits && Session->Filled && Session->Interlaced == Session->Fields)
        return VenusCommand(Session, COMMAND_CONTINUE, 0);
    if (Session->Filled)
    {
        /* All buffers come back before others take their place */
        VenusForget(Session, VENUS_EVENT_FLUSHED);
        Status = VenusSend(Session->Hardware, Packet, sizeof(Packet));
        if (NT_SUCCESS(Status))
            Status = VenusAwaitReply(Session, VENUS_EVENT_FLUSHED);
        if (!NT_SUCCESS(Status))
            return Status;
        VenusForget(Session, VENUS_EVENT_PICTURE);
    }
    Status = VenusSetOutput(Session);
    if (NT_SUCCESS(Status))
        Status = VenusSetInternal(Session, TRUE);
    if (NT_SUCCESS(Status))
        Status = VenusCommand(Session, COMMAND_CONTINUE, 0);
    return NT_SUCCESS(Status) ? VenusFillAll(Session) : Status;
}

NTSTATUS
VenusDecode(
    _Inout_ PVENUS_SESSION Session,
    _In_ ULONG Bytes,
    _Out_ PVENUS_MEMORY *Picture)
{
    ULONG Packet[15] = { 0, COMMAND_EMPTY, Session->Id }, Idle, Index;
    NTSTATUS Status = STATUS_SUCCESS;

    *Picture = NULL;
    if (!Session->Started || !Bytes || Bytes > Session->Input.Size)
        return STATUS_INVALID_PARAMETER;
    /* The caller has read the picture of the last call */
    VenusLock(Session->Hardware);
    Idle = Session->Filled ? Session->Idle : 0;
    Session->Idle = 0;
    ++Session->Stamp;
    Session->Events &= ~(VENUS_EVENT_INPUT | VENUS_EVENT_PICTURE);
    VenusUnlock(Session->Hardware);
    for (Index = 0; NT_SUCCESS(Status) && Index < TAG_COUNT; ++Index)
    {
        if (Idle & (1UL << Index))
            Status = VenusFill(Session, Index);
    }
    Packet[4] = Session->Stamp;
    Packet[9] = Session->Input.Size;
    Packet[10] = Bytes;
    Packet[12] = Session->Input.Address;
    KeMemoryBarrier();
    if (NT_SUCCESS(Status))
        Status = VenusSend(Session->Hardware, Packet, sizeof(Packet));
    if (NT_SUCCESS(Status))
        Status = VenusAwait(Session, VENUS_EVENT_INPUT | VENUS_EVENT_PICTURE | VENUS_EVENT_CHANGED, VENUS_REPLY_MILLISECONDS);
    while (NT_SUCCESS(Status) && !(Session->Events & VENUS_EVENT_PICTURE))
    {
        if (Session->Events & VENUS_EVENT_CHANGED)
            Status = VenusFollowChange(Session);
        if (NT_SUCCESS(Status))
            Status = VenusAwait(Session, VENUS_EVENT_PICTURE | VENUS_EVENT_CHANGED, VENUS_PICTURE_MILLISECONDS);
    }
    if (Status == STATUS_IO_TIMEOUT && (Session->Events & VENUS_EVENT_INPUT))
        return STATUS_NO_DATA_DETECTED;
    if (!NT_SUCCESS(Status))
        return Status;
    VenusLock(Session->Hardware);
    Session->Idle |= 1UL << Session->PictureTag;
    VenusUnlock(Session->Hardware);
    *Picture = VenusTagged(Session, Session->PictureTag);
    if (!(*Picture)->Data)
        return STATUS_IO_DEVICE_ERROR;
    VenusInvalidate(Session->Hardware, *Picture);
    return STATUS_SUCCESS;
}

VOID
VenusCloseSession(
    _Inout_ PVENUS_SESSION Session)
{
    PVENUS_HARDWARE Hardware = Session->Hardware;
    ULONG Index;

    if (!Session->Open)
        return;
    /* After a failure of this session, the steps still give the memory back */
    VenusForget(Session, VENUS_EVENT_FAILED);
    /* Without an answer the firmware counts as failed, and then VenusCommand does nothing */
    if (!Hardware->Failed)
    {
        if (Session->Started)
            VenusCommand(Session, COMMAND_STOP, VENUS_EVENT_STOPPED);
        if (Session->Loaded)
            VenusCommand(Session, COMMAND_RELEASE, VENUS_EVENT_RELEASED);
        VenusCommand(Session, COMMAND_CLOSE, VENUS_EVENT_ENDED);
    }
    VenusLock(Hardware);
    Hardware->Sessions[Session->Id - 1] = NULL;
    VenusUnlock(Hardware);
    for (Index = 0; Index < VENUS_INTERNAL_COUNT; ++Index)
        VenusFree(Hardware, &Session->Internal[Index]);
    for (Index = 0; Index < VENUS_REFERENCE_LIMIT; ++Index)
        VenusFree(Hardware, &Session->References[Index]);
    for (Index = 0; Index < VENUS_PICTURE_LIMIT; ++Index)
        VenusFree(Hardware, &Session->Pictures[Index]);
    VenusFree(Hardware, &Session->Input);
    Session->Open = Session->Loaded = Session->Started = Session->Filled = FALSE;
}
