/*
 * PROJECT:     LiberNT Qualcomm Venus Video Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Video hardware and its firmware interface, without calls to the system
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define VENUS_REGISTERS_SPAN        0xe3000
#define VENUS_CLOCKS_SPAN           0x1000
/* The clocks in the global controller that lead here */
#define VENUS_GLOBAL_CLOCKS_OFFSET  0xb000
#define VENUS_GLOBAL_CLOCKS_SPAN    0x1000
#define VENUS_CODEC_COUNT           2

/* What the firmware may use for memory that is not protected */
#define VENUS_ADDRESS_LOW           0x70800000UL
#define VENUS_ADDRESS_HIGH          0xe0000000UL

#define VENUS_QUEUE_COUNT           3
#define VENUS_QUEUE_COMMANDS        0
#define VENUS_QUEUE_MESSAGES        1
#define VENUS_QUEUE_DEBUG           2
#define VENUS_QUEUE_BYTES           0xc8000
#define VENUS_PACKET_BYTES          0x3000
#define VENUS_SHARED_BYTES          0x300000

#define VENUS_CODEC_H264            0x0002
#define VENUS_CODEC_MPEG2           0x0010
#define VENUS_CODEC_VP8             0x1000
#define VENUS_CODEC_HEVC            0x2000
#define VENUS_CODEC_VP9             0x4000

#define VENUS_BUFFER_INPUT          1
#define VENUS_BUFFER_REFERENCE      2
#define VENUS_BUFFER_PICTURE        3
#define VENUS_BUFFER_KINDS          9

#define VENUS_INTERNAL_COUNT        5
#define VENUS_REFERENCE_LIMIT       24
#define VENUS_PICTURE_LIMIT         4
#define VENUS_SESSION_LIMIT         16

/* Replies and news, as bits of VENUS_SESSION.Events */
#define VENUS_EVENT_INITIALIZED     0x0001
#define VENUS_EVENT_ENDED           0x0002
#define VENUS_EVENT_LOADED          0x0004
#define VENUS_EVENT_STARTED         0x0008
#define VENUS_EVENT_STOPPED         0x0010
#define VENUS_EVENT_RELEASED        0x0020
#define VENUS_EVENT_REQUIREMENTS    0x0040
#define VENUS_EVENT_FLUSHED         0x0080
#define VENUS_EVENT_CHANGED         0x0100
#define VENUS_EVENT_INPUT           0x0200
#define VENUS_EVENT_PICTURE         0x0400
#define VENUS_EVENT_BUFFERS_BACK    0x0800
#define VENUS_EVENT_FAILED          0x8000

typedef struct _VENUS_MEMORY
{
    PUCHAR Data;
    ULONG Address;
    ULONG Size;
    PVOID Owner;
} VENUS_MEMORY, *PVENUS_MEMORY;

typedef enum _VENUS_USE
{
    VenusForFirmware,       /* has no address for the processor */
    VenusForWriting,
    VenusForReading
} VENUS_USE;

typedef struct _VENUS_REQUIREMENT
{
    ULONG Size;
    ULONG Count;
} VENUS_REQUIREMENT, *PVENUS_REQUIREMENT;

typedef struct _VENUS_HARDWARE VENUS_HARDWARE, *PVENUS_HARDWARE;

typedef struct _VENUS_SESSION
{
    PVENUS_HARDWARE Hardware;
    ULONG Id;
    ULONG Codec;
    ULONG Width;
    ULONG Height;
    BOOLEAN TenBit;
    BOOLEAN Open;
    BOOLEAN Loaded;
    BOOLEAN Started;
    BOOLEAN Filled;

    /* Changed by the messages of the firmware */
    volatile ULONG Events;
    ULONG Error;
    VENUS_REQUIREMENT Requirements[VENUS_BUFFER_KINDS];
    BOOLEAN ChangeFits;
    BOOLEAN Interlaced;
    /* The buffers are set up for interlaced pictures, which come as two compressed fields */
    BOOLEAN Fields;
    ULONG PictureFlags;
    ULONG PictureTag;
    /* Pictures that the firmware does not have, as bits */
    ULONG Idle;
    ULONG Stamp;

    VENUS_MEMORY Internal[VENUS_INTERNAL_COUNT];
    ULONG ReferenceCount;
    VENUS_MEMORY References[VENUS_REFERENCE_LIMIT];
    ULONG PictureCount;
    VENUS_MEMORY Pictures[VENUS_PICTURE_LIMIT];
    VENUS_MEMORY Input;
    ULONG InputCount;
} VENUS_SESSION, *PVENUS_SESSION;

struct _VENUS_HARDWARE
{
    PVOID Owner;
    PUCHAR Registers;
    PUCHAR Clocks;
    PUCHAR GlobalClocks;
    ULONG CodecCount;
    VENUS_MEMORY Shared;
    BOOLEAN Ready;
    BOOLEAN Failed;
    CHAR Version[128];
    PVENUS_SESSION Sessions[VENUS_SESSION_LIMIT];
    ULONG Packet[VENUS_PACKET_BYTES / sizeof(ULONG)];
};

/* What the system provides */
NTSTATUS
VenusAllocate(
    _Inout_ PVENUS_HARDWARE Hardware,
    _In_ ULONG Size,
    _In_ VENUS_USE Use,
    _Out_ PVENUS_MEMORY Memory);

VOID
VenusFree(
    _Inout_ PVENUS_HARDWARE Hardware,
    _Inout_ PVENUS_MEMORY Memory);

/* Before the processor reads what the firmware wrote */
VOID
VenusInvalidate(
    _In_ PVENUS_HARDWARE Hardware,
    _In_ const VENUS_MEMORY *Memory);

NTSTATUS
VenusSecureCall(
    _In_ ULONG Function,
    _In_ ULONG Shape,
    _In_reads_(4) const ULONG64 *Arguments);

/* Returns after the firmware sent something, or after some milliseconds */
VOID
VenusPause(
    _Inout_ PVENUS_HARDWARE Hardware,
    _Inout_opt_ PVENUS_SESSION Session);

/* Commands from several sessions must not mix */
VOID
VenusLock(
    _Inout_ PVENUS_HARDWARE Hardware);

VOID
VenusUnlock(
    _Inout_ PVENUS_HARDWARE Hardware);

VOID
VenusNotify(
    _Inout_ PVENUS_SESSION Session);

/* Milliseconds from a fixed start */
ULONG64
VenusClock(VOID);

/* power.c */
NTSTATUS
VenusPowerUp(
    _In_ PVENUS_HARDWARE Hardware);

VOID
VenusPowerDown(
    _In_ PVENUS_HARDWARE Hardware);

VOID
VenusPowerToHardware(
    _In_ PVENUS_HARDWARE Hardware);

/* hfi.c */
NTSTATUS
VenusStartFirmware(
    _Inout_ PVENUS_HARDWARE Hardware);

VOID
VenusHaltFirmware(
    _Inout_ PVENUS_HARDWARE Hardware);

VOID
VenusAcknowledge(
    _In_ PVENUS_HARDWARE Hardware);

VOID
VenusReceive(
    _Inout_ PVENUS_HARDWARE Hardware);

VOID
VenusFail(
    _Inout_ PVENUS_HARDWARE Hardware);

NTSTATUS
VenusSend(
    _Inout_ PVENUS_HARDWARE Hardware,
    _Inout_updates_bytes_(Size) PULONG Packet,
    _In_ ULONG Size);

/* decoder.c */
VOID
VenusSessionMessage(
    _Inout_ PVENUS_SESSION Session,
    _In_reads_(Words) const ULONG *Packet,
    _In_ ULONG Words);

ULONG
VenusPicturePitch(
    _In_ ULONG Width,
    _In_ BOOLEAN TenBit);

ULONG
VenusPictureRows(
    _In_ ULONG Height);

ULONG
VenusPictureBytes(
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ BOOLEAN TenBit);

ULONG
VenusFieldChromaOffset(
    _In_ ULONG Width,
    _In_ ULONG Height);

ULONG
VenusFieldBytes(
    _In_ ULONG Width,
    _In_ ULONG Height);

NTSTATUS
VenusOpenSession(
    _Inout_ PVENUS_HARDWARE Hardware,
    _Inout_ PVENUS_SESSION Session,
    _In_ ULONG Codec,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ BOOLEAN TenBit);

/* The bitstream is in Session->Input. On success, Picture is the linear picture, until the next call,
 * or with Session->Fields the upper and the lower field, compressed.
 * STATUS_NO_DATA_DETECTED: the firmware could not make a picture from it. */
NTSTATUS
VenusDecode(
    _Inout_ PVENUS_SESSION Session,
    _In_ ULONG Bytes,
    _Out_ PVENUS_MEMORY *Picture);

VOID
VenusCloseSession(
    _Inout_ PVENUS_SESSION Session);
