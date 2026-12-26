/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sets up the Wi-Fi firmware that runs inside the modem
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#define QCM_WIFI_REGISTER           0x20
#define QCM_WIFI_FIRMWARE_READY     0x21
#define QCM_WIFI_MODE               0x22
#define QCM_WIFI_PIPES              0x23
#define QCM_WIFI_DESCRIBE           0x24
#define QCM_WIFI_BOARD_FILE         0x25
#define QCM_WIFI_CALIBRATION        0x26
#define QCM_WIFI_MEMORY_SEEN        0x2b
#define QCM_WIFI_PINS               0x2c
#define QCM_WIFI_MEMORY             0x2d
#define QCM_WIFI_MEMORY_READY       0x2e

/* The board file holds the antenna and power tables of the product. The firmware takes it in pieces. */
#define QCM_BOARD_FILE              "bdwlan.bin"
#define QCM_BOARD_PIECE             6144

#define QCM_WIFI_MODE_NORMAL        0
#define QCM_WIFI_MODE_OFF           4

/* Any number names this client */
#define QCM_WIFI_CLIENT             0x544e424c

#pragma pack(push, 1)
typedef struct _QCM_WIFI_REGION
{
    ULONG64 Physical;
    ULONG Size;
    UCHAR Secure;
} QCM_WIFI_REGION, *PQCM_WIFI_REGION;

typedef struct _QCM_BOARD_MESSAGE
{
    UCHAR Kind;
    USHORT Transaction;
    USHORT Id;
    USHORT Length;
    UCHAR ValidTag;
    USHORT ValidLength;
    UCHAR Valid;
    UCHAR FileTag;
    USHORT FileLength;
    ULONG File;
    UCHAR TotalTag;
    USHORT TotalLength;
    ULONG Total;
    UCHAR PieceTag;
    USHORT PieceLength;
    ULONG Piece;
    UCHAR EndTag;
    USHORT EndLength;
    UCHAR End;
    UCHAR DataTag;
    USHORT DataLength;
    USHORT DataBytes;
    UCHAR Data[QCM_BOARD_PIECE];
} QCM_BOARD_MESSAGE, *PQCM_BOARD_MESSAGE;
#pragma pack(pop)

static
VOID
QcmWifiSetState(
    _Inout_ PQCM_LINK Link,
    _In_ QCM_WIFI_STATE State)
{
    Link->WifiState = State;
    if (State == QcmWifiReady || State == QcmWifiRunning || State == QcmWifiFailed || State == QcmWifiAbsent)
        QcmWifiChanged(Link);
}

NTSTATUS
QcmWifiSend(
    _Inout_ PQCM_LINK Link,
    _In_ const QCM_QMI *Message)
{
    return Link->WifiPort ? QcmQmiSend(Link, Link->WifiLocalPort, Link->WifiPort, Message) : STATUS_DEVICE_NOT_READY;
}

static
VOID
QcmWifiRequest(
    _Inout_ PQCM_LINK Link,
    _In_ USHORT Id)
{
    QCM_QMI Message;

    QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, Id);
    QcmWifiSend(Link, &Message);
}

static
VOID
QcmWifiSetMode(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Mode)
{
    UCHAR Debug = 0;
    QCM_QMI Message;

    QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_WIFI_MODE);
    QcmQmiAdd(&Message, 0x01, &Mode, sizeof(Mode));
    QcmQmiAdd(&Message, 0x10, &Debug, sizeof(Debug));
    QcmWifiSend(Link, &Message);
}

static
NTSTATUS
QcmWifiSendBoardPiece(
    _Inout_ PQCM_LINK Link)
{
    ULONG Size = 0, Bytes;
    const UCHAR *Board = QcmFindFile(Link, QCM_BOARD_FILE, &Size);
    PQCM_BOARD_MESSAGE Message;
    NTSTATUS Status;

    if (!Board || Link->BoardSent >= Size)
    {
        DPRINT1("qcmodem: no board file %s\n", QCM_BOARD_FILE);
        return STATUS_NOT_FOUND;
    }
    Message = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Message), QCM_TAG);
    if (!Message)
        return STATUS_INSUFFICIENT_RESOURCES;
    Bytes = min(Size - Link->BoardSent, QCM_BOARD_PIECE);

    Message->Kind = QCM_REQUEST;
    Message->Transaction = ++Link->Transaction;
    Message->Id = QCM_WIFI_BOARD_FILE;
    Message->Length = (USHORT)(FIELD_OFFSET(QCM_BOARD_MESSAGE, Data) - FIELD_OFFSET(QCM_BOARD_MESSAGE, ValidTag) + Bytes);
    Message->ValidTag = 0x01;
    Message->ValidLength = sizeof(Message->Valid);
    Message->Valid = 1;
    Message->FileTag = 0x10;
    Message->FileLength = sizeof(Message->File);
    Message->File = 0;
    Message->TotalTag = 0x11;
    Message->TotalLength = sizeof(Message->Total);
    Message->Total = Size;
    Message->PieceTag = 0x12;
    Message->PieceLength = sizeof(Message->Piece);
    Message->Piece = Link->BoardSent / QCM_BOARD_PIECE;
    Message->EndTag = 0x14;
    Message->EndLength = sizeof(Message->End);
    Message->End = (Bytes == Size - Link->BoardSent);
    Message->DataTag = 0x13;
    Message->DataLength = (USHORT)(sizeof(Message->DataBytes) + Bytes);
    Message->DataBytes = (USHORT)Bytes;
    RtlCopyMemory(Message->Data, Board + Link->BoardSent, Bytes);
    Status = QcmRouterSend(Link, QCM_PACKET_DATA, Link->WifiLocalPort, Link->WifiPort, Message, FIELD_OFFSET(QCM_BOARD_MESSAGE, Data) + Bytes);
    ExFreePoolWithTag(Message, QCM_TAG);
    Link->BoardSent += Bytes;
    return Status;
}

/* Both the description and the notice about the memory must have arrived. Their order varies. */
static
VOID
QcmWifiContinue(
    _Inout_ PQCM_LINK Link)
{
    if (Link->WifiState != QcmWifiBoardFile || !Link->WifiMemorySeen || Link->BoardSent)
        return;
    if (!NT_SUCCESS(QcmWifiSendBoardPiece(Link)))
        QcmWifiSetState(Link, QcmWifiFailed);
}

/* The firmware divides its memory into parts that the radio's copy engines may see and parts they may not */
static
BOOLEAN
QcmWifiShareMemory(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Size = 0, Index, Owners;
    const UCHAR *List = QcmQmiFind(Data, Length, 3, 1, &Size);
    QCM_WIFI_REGION Region;

    if (!List || Size < 1 + List[0] * sizeof(Region))
        return FALSE;
    for (Index = 0; Index < List[0]; ++Index)
    {
        RtlCopyMemory(&Region, List + 1 + Index * sizeof(Region), sizeof(Region));
        DPRINT1("qcmodem: Wi-Fi memory %llx, %lx bytes, %s\n", Region.Physical, Region.Size, Region.Secure ? "secure" : "shared");
        if (Region.Physical < Link->WifiMemory.Physical || Region.Physical - Link->WifiMemory.Physical > Link->WifiMemory.Size ||
            Region.Size > Link->WifiMemory.Size - (ULONG)(Region.Physical - Link->WifiMemory.Physical))
        {
            return FALSE;
        }
        Owners = QCM_OWNER_MODEM | QCM_OWNER_WIFI | (Region.Secure ? 0 : QCM_OWNER_WIFI_COPY);
        if (!NT_SUCCESS(QcmSetOwners(Link, Region.Physical, Region.Size, QCM_OWNER_LOCAL, Owners)))
            return FALSE;
    }
    return TRUE;
}

static
VOID
QcmWifiDescribed(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PQCM_WIFI_INFO Info = &Link->WifiInfo;
    const UCHAR *Value;
    ULONG Size = 0;

    Value = QcmQmiFind(Data, Length, 0x10, 8, NULL);
    if (Value)
    {
        RtlCopyMemory(&Info->Chip, Value, 4);
        RtlCopyMemory(&Info->Family, Value + 4, 4);
    }
    Value = QcmQmiFind(Data, Length, 0x11, 4, NULL);
    if (Value)
        RtlCopyMemory(&Info->Board, Value, 4);
    Value = QcmQmiFind(Data, Length, 0x12, 4, NULL);
    if (Value)
        RtlCopyMemory(&Info->System, Value, 4);
    Value = QcmQmiFind(Data, Length, 0x13, 4, NULL);
    if (Value)
        RtlCopyMemory(&Info->Version, Value, 4);
    Value = QcmQmiFind(Data, Length, 0x14, 1, &Size);
    if (Value)
        RtlCopyMemory(Info->Build, Value, min(Size, sizeof(Info->Build) - 1));
    DPRINT1("qcmodem: Wi-Fi chip %lx, family %lx, board %lx, firmware %lx %s\n",
            Info->Chip, Info->Family, Info->Board, Info->Version, Info->Build);
}

static
VOID
QcmWifiMessage(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    USHORT Transaction, Id;
    const UCHAR *Result;
    UCHAR Kind;

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(LocalPort);

    if (RemotePort != Link->WifiPort || !QcmQmiParse(Data, Length, &Kind, &Transaction, &Id))
        return;

    if (Kind == QCM_INDICATION)
    {
        DPRINT1("qcmodem: Wi-Fi notice %x\n", Id);
        if (Id == QCM_WIFI_FIRMWARE_READY)
        {
            QcmWifiSetState(Link, QcmWifiReady);
        }
        else if (Id == QCM_WIFI_MEMORY_SEEN)
        {
            Link->WifiMemorySeen = TRUE;
            QcmWifiContinue(Link);
        }
        return;
    }
    Result = QcmQmiFind(Data, Length, QCM_TAG_RESULT, 4, NULL);
    if (Kind != QCM_RESPONSE || !Result)
        return;
    /* The firmware uses the board file even when it does not like its checksum, which it reports after the last piece */
    if ((Result[0] || Result[1]) && Id != QCM_WIFI_BOARD_FILE)
    {
        DPRINT1("qcmodem: Wi-Fi request %x failed, error %u\n", Id, Result[2] | (Result[3] << 8));
        if (Link->WifiState != QcmWifiReady && Link->WifiState != QcmWifiRunning)
            QcmWifiSetState(Link, QcmWifiFailed);
        return;
    }

    switch (Id)
    {
        case QCM_WIFI_REGISTER:
        {
            ULONG64 Physical = Link->WifiMemory.Physical;
            QCM_QMI Message;

            QcmWifiSetState(Link, QcmWifiMemory);
            QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_WIFI_MEMORY);
            QcmQmiAdd(&Message, 1, &Physical, sizeof(Physical));
            QcmQmiAdd(&Message, 2, &Link->WifiMemory.Size, sizeof(ULONG));
            QcmWifiSend(Link, &Message);
            break;
        }

        case QCM_WIFI_MEMORY:
            if (!QcmWifiShareMemory(Link, Data, Length))
            {
                QcmWifiSetState(Link, QcmWifiFailed);
                break;
            }
            QcmWifiSetState(Link, QcmWifiMemoryReady);
            QcmWifiRequest(Link, QCM_WIFI_MEMORY_READY);
            break;

        case QCM_WIFI_MEMORY_READY:
            QcmWifiSetState(Link, QcmWifiDescribing);
            QcmWifiRequest(Link, QCM_WIFI_DESCRIBE);
            break;

        case QCM_WIFI_DESCRIBE:
            QcmWifiDescribed(Link, Data, Length);
            QcmWifiSetState(Link, QcmWifiBoardFile);
            QcmWifiContinue(Link);
            break;

        case QCM_WIFI_BOARD_FILE:
        {
            UCHAR None = 0;
            ULONG Size = 0;
            QCM_QMI Message;

            DPRINT1("qcmodem: board file, %lu bytes, result %u, error %u\n", Link->BoardSent, Result[0], Result[2]);
            if (QcmFindFile(Link, QCM_BOARD_FILE, &Size) && Link->BoardSent < Size)
            {
                if (Result[0] || !NT_SUCCESS(QcmWifiSendBoardPiece(Link)))
                    QcmWifiSetState(Link, QcmWifiFailed);
                break;
            }

            /* No saved calibration: the firmware makes its own */
            QcmWifiSetState(Link, QcmWifiCalibration);
            QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_WIFI_CALIBRATION);
            QcmQmiAdd(&Message, 1, &None, sizeof(None));
            QcmWifiSend(Link, &Message);
            break;
        }

        case QCM_WIFI_CALIBRATION:
            if (Link->WifiState == QcmWifiCalibration)
                QcmWifiSetState(Link, QcmWifiWaiting);
            break;

        case QCM_WIFI_PIPES:
            if (Link->WifiState != QcmWifiConfiguring)
                break;
            QcmWifiSetState(Link, QcmWifiStarting);
            QcmWifiSetMode(Link, QCM_WIFI_MODE_NORMAL);
            break;

        case QCM_WIFI_MODE:
            QcmWifiSetState(Link, Link->WifiState == QcmWifiStarting ? QcmWifiRunning : QcmWifiReady);
            break;
    }
}

/* Adds a list of fixed-size entries, with their number in front */
static
BOOLEAN
QcmWifiAddList(
    _Inout_ PQCM_QMI Message,
    _In_ UCHAR Tag,
    _In_ const VOID *Entries,
    _In_ ULONG Count,
    _In_ ULONG EntrySize,
    _In_ ULONG Maximum)
{
    UCHAR List[1 + QCWLAN_MAXIMUM_SERVICES * sizeof(QCWLAN_SERVICE)];

    if (Count > Maximum || 1 + Count * EntrySize > sizeof(List))
        return FALSE;
    List[0] = (UCHAR)Count;
    RtlCopyMemory(List + 1, Entries, Count * EntrySize);
    QcmQmiAdd(Message, Tag, List, 1 + Count * EntrySize);
    return TRUE;
}

NTSTATUS
QcmWifiEnable(
    _Inout_ PQCM_LINK Link,
    _In_ const QCWLAN_SETUP *Setup)
{
    QCM_QMI Message;

    if (Link->WifiState != QcmWifiReady)
        return STATUS_DEVICE_NOT_READY;
    QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_WIFI_PIPES);
    if (!QcmWifiAddList(&Message, 0x11, Setup->Pipes, Setup->PipeCount, sizeof(*Setup->Pipes), QCWLAN_MAXIMUM_PIPES) ||
        !QcmWifiAddList(&Message, 0x12, Setup->Services, Setup->ServiceCount, sizeof(*Setup->Services), QCWLAN_MAXIMUM_SERVICES) ||
        !QcmWifiAddList(&Message, 0x13, Setup->Shadows, Setup->ShadowCount, sizeof(*Setup->Shadows), QCWLAN_MAXIMUM_SHADOWS))
    {
        return STATUS_INVALID_PARAMETER;
    }
    QcmWifiSetState(Link, QcmWifiConfiguring);
    return QcmWifiSend(Link, &Message);
}

VOID
QcmWifiDisable(
    _Inout_ PQCM_LINK Link)
{
    if (Link->WifiState == QcmWifiRunning || Link->WifiState == QcmWifiStarting)
    {
        Link->WifiState = QcmWifiRunning;
        QcmWifiSetMode(Link, QCM_WIFI_MODE_OFF);
    }
}

VOID
QcmWifiArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port)
{
    ULONG Client = QCM_WIFI_CLIENT;
    UCHAR Enable = 1;
    QCM_QMI Message;

    if (!Link->WifiLocalPort)
        Link->WifiLocalPort = QcmRouterOpenPort(Link, QcmWifiMessage, NULL);
    Link->WifiPort = Port;
    Link->WifiMemorySeen = FALSE;
    Link->BoardSent = 0;
    if (!Link->WifiLocalPort || !NT_SUCCESS(QcmSetRadioPower(Link, TRUE)))
    {
        QcmWifiSetState(Link, QcmWifiFailed);
        return;
    }

    /* Ask to be told when the firmware and its memory are ready, and about the radio's pins */
    QcmWifiSetState(Link, QcmWifiRegistering);
    QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_WIFI_REGISTER);
    QcmQmiAdd(&Message, 0x10, &Enable, sizeof(Enable));
    QcmQmiAdd(&Message, 0x13, &Enable, sizeof(Enable));
    QcmQmiAdd(&Message, 0x14, &Enable, sizeof(Enable));
    QcmQmiAdd(&Message, 0x15, &Client, sizeof(Client));
    QcmWifiSend(Link, &Message);
}
