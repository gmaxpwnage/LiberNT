/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the modem needs from this side: storage areas, files and the list of its own parts
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#define QCM_SERVICE_STORAGE         14
#define QCM_SERVICE_REGISTRY        64
#define QCM_SERVICE_FILES           4096
#define QCM_INSTANCE_STORAGE        1
#define QCM_INSTANCE_REGISTRY       0x101
#define QCM_INSTANCE_FILES          1

#define QCM_STORAGE_OPEN            1
#define QCM_STORAGE_CLOSE           2
#define QCM_STORAGE_TRANSFER        3
#define QCM_STORAGE_BUFFER          4
#define QCM_STORAGE_ERROR           5
#define QCM_STORAGE_SECTOR          512

#define QCM_REGISTRY_FIND           33
#define QCM_MODEM_INSTANCE          180
#define QCM_AUDIO_INSTANCE          74

#define QCM_NOTIFIER_LISTEN         32
#define QCM_NOTIFIER_STATE          34
#define QCM_NOTIFIER_STATE_SEEN     35
#define QCM_WIFI_PART               "msm/modem/wlan_pd"

/* File transfers follow TFTP (RFC 1350, options by RFC 2347), with the options of this modem */
#define QCM_FILES_READ              1
#define QCM_FILES_WRITE             2
#define QCM_FILES_DATA              3
#define QCM_FILES_ACK               4
#define QCM_FILES_ERROR             5
#define QCM_FILES_OPTIONS_OK        6
#define QCM_FILES_NOT_FOUND         1
#define QCM_FILES_NO_SPACE          3
#define QCM_FILES_HEADER            4
#define QCM_FILES_BLOCK_MAXIMUM     0x2000

#pragma pack(push, 1)
typedef struct _QCM_STORAGE_PIECE
{
    ULONG Sector;
    ULONG Physical;
    ULONG Sectors;
} QCM_STORAGE_PIECE, *PQCM_STORAGE_PIECE;
#pragma pack(pop)

typedef enum _QCM_OPTION
{
    QcmBlockSize,
    QcmTimeout,
    QcmTotalSize,
    QcmWindow,
    QcmReadSize,
    QcmSeek,
    QcmOptionCount
} QCM_OPTION;

static const PCSTR QcmOptionNames[QcmOptionCount] = { "blksize", "timeoutms", "tsize", "wsize", "rsize", "seek" };

static
ULONG
QcmReadUlong(
    _In_reads_bytes_(4) const UCHAR *Data)
{
    return Data[0] | (Data[1] << 8) | (Data[2] << 16) | ((ULONG)Data[3] << 24);
}

static
BOOLEAN
QcmTagIsText(
    _In_reads_bytes_(Size) const UCHAR *Data,
    _In_ ULONG Size,
    _In_z_ PCSTR Text)
{
    ULONG Length = (ULONG)strlen(Text);

    return Size >= Length && !strncmp((PCSTR)Data, Text, Length) && (Size == Length || !Data[Length]);
}

static
BOOLEAN
QcmStorageTransfer(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const UCHAR *Handle, *Direction, *Pieces;
    const QCM_STORAGE_PIECE *Piece;
    ULONG PiecesSize = 0, Index, Offset, Bytes;
    PQCM_STORAGE Storage;

    Handle = QcmQmiFind(Data, Length, 1, sizeof(ULONG), NULL);
    Direction = QcmQmiFind(Data, Length, 2, sizeof(UCHAR), NULL);
    Pieces = QcmQmiFind(Data, Length, 3, sizeof(UCHAR), &PiecesSize);
    if (!Handle || !Direction || !Pieces || PiecesSize < 1 + Pieces[0] * sizeof(*Piece))
        return FALSE;
    Index = QcmReadUlong(Handle);
    if (!Index || Index > QCM_STORAGE_COUNT)
        return FALSE;
    Storage = &Link->Storage[Index - 1];

    Piece = (const QCM_STORAGE_PIECE *)(Pieces + 1);
    for (Index = 0; Index < Pieces[0]; ++Index, ++Piece)
    {
        if (Piece->Sector >= Storage->Size / QCM_STORAGE_SECTOR ||
            Piece->Sectors > Storage->Size / QCM_STORAGE_SECTOR - Piece->Sector ||
            Piece->Physical < Link->AreaPhysical || Piece->Physical - Link->AreaPhysical > Link->AreaSize ||
            Piece->Sectors > (Link->AreaSize - (ULONG)(Piece->Physical - Link->AreaPhysical)) / QCM_STORAGE_SECTOR)
        {
            DPRINT1("qcmodem: %s: transfer out of range, sector %lx, %lx sectors, memory %lx\n",
                    Storage->Path, Piece->Sector, Piece->Sectors, Piece->Physical);
            return FALSE;
        }
        Offset = (ULONG)(Piece->Physical - Link->AreaPhysical);
        Bytes = Piece->Sectors * QCM_STORAGE_SECTOR;
        DPRINT("qcmodem: %s: %s %lx bytes at %lx\n", Storage->Path, *Direction ? "write" : "read", Bytes, Piece->Sector * QCM_STORAGE_SECTOR);
        if (*Direction)
            QcmCopy(Storage->Data + Piece->Sector * QCM_STORAGE_SECTOR, Link->Area + Offset, Bytes);
        else
            QcmCopy(Link->Area + Offset, Storage->Data + Piece->Sector * QCM_STORAGE_SECTOR, Bytes);
    }
    KeMemoryBarrier();
    return TRUE;
}

static
VOID
QcmStorageRequest(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Index, Handle, PathSize = 0;
    USHORT Transaction, Id;
    const UCHAR *Path;
    QCM_QMI Answer;
    UCHAR Kind;

    UNREFERENCED_PARAMETER(Context);

    if (!QcmQmiParse(Data, Length, &Kind, &Transaction, &Id) || Kind != QCM_REQUEST)
        return;
    QcmQmiStart(&Answer, QCM_RESPONSE, Transaction, Id);
    switch (Id)
    {
        case QCM_STORAGE_OPEN:
            Path = QcmQmiFind(Data, Length, 1, 1, &PathSize);
            for (Index = 0; Path && Index < QCM_STORAGE_COUNT; ++Index)
            {
                if (Link->Storage[Index].Data && QcmTagIsText(Path, PathSize, Link->Storage[Index].Path))
                    break;
            }
            if (!Path || Index == QCM_STORAGE_COUNT)
            {
                /* The modem also asks for areas that only some products have */
                QcmQmiAddResult(&Answer, FALSE);
                break;
            }
            DPRINT("qcmodem: storage area %s opened\n", Link->Storage[Index].Path);
            Handle = Index + 1;
            QcmQmiAddResult(&Answer, TRUE);
            QcmQmiAdd(&Answer, 0x10, &Handle, sizeof(Handle));
            break;

        case QCM_STORAGE_TRANSFER:
            QcmQmiAddResult(&Answer, QcmStorageTransfer(Link, Data, Length));
            break;

        case QCM_STORAGE_BUFFER:
            QcmQmiAddResult(&Answer, TRUE);
            QcmQmiAdd(&Answer, 0x10, &Link->AreaPhysical, sizeof(Link->AreaPhysical));
            break;

        case QCM_STORAGE_ERROR:
            QcmQmiAddResult(&Answer, TRUE);
            QcmQmiAdd(&Answer, 0x10, "", 1);
            break;

        case QCM_STORAGE_CLOSE:
            QcmQmiAddResult(&Answer, TRUE);
            break;

        default:
            DPRINT1("qcmodem: unknown storage request %u\n", Id);
            QcmQmiAddResult(&Answer, FALSE);
            break;
    }
    QcmQmiSend(Link, LocalPort, RemotePort, &Answer);
}

static
VOID
QcmRegistryRequest(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    static const struct
    {
        USHORT Node;
        UCHAR Instance;
        PCSTR Service;
        PCSTR Part;
    } Parts[] =
    {
        { QCM_NODE_MODEM, QCM_MODEM_INSTANCE, "tms/servreg", "msm/modem/root_pd" },
        { QCM_NODE_MODEM, QCM_MODEM_INSTANCE, "wlan/fw", QCM_WIFI_PART },
        { QCM_NODE_MODEM, QCM_MODEM_INSTANCE, "kernel/elf_loader", QCM_WIFI_PART },
        { QCM_NODE_AUDIO, QCM_AUDIO_INSTANCE, "tms/servreg", "msm/adsp/root_pd" },
        { QCM_NODE_AUDIO, QCM_AUDIO_INSTANCE, "avs/audio", "msm/adsp/audio_pd" },
        /* With an answer, the audio processor restarts a part that fails, and not everything */
        { QCM_NODE_AUDIO, QCM_AUDIO_INSTANCE, "tms/pdr_enabled", "msm/adsp/root_pd" },
    };
    USHORT Transaction, Id, Found = 0, Revision = 1;
    ULONG Index, NameSize = 0, Instance, Used;
    UCHAR Kind, List[64];
    const UCHAR *Name;
    QCM_QMI Answer;

    UNREFERENCED_PARAMETER(Context);

    if (!QcmQmiParse(Data, Length, &Kind, &Transaction, &Id) || Kind != QCM_REQUEST)
        return;
    QcmQmiStart(&Answer, QCM_RESPONSE, Transaction, Id);
    QcmQmiAddResult(&Answer, TRUE);
    Name = QcmQmiFind(Data, Length, 1, 1, &NameSize);
    if (Id == QCM_REGISTRY_FIND && Name)
    {
        DPRINT("qcmodem: processor %u looks for %.*s\n", Link->Peer->Host, (int)NameSize, (PCSTR)Name);
        for (Index = 0; Index < RTL_NUMBER_OF(Parts) && !Found; ++Index)
        {
            if (Parts[Index].Node != Link->Peer->Node || !QcmTagIsText(Name, NameSize, Parts[Index].Service))
                continue;
            /* One entry: length and name of the part, instance, and no data of its own */
            RtlZeroMemory(List, sizeof(List));
            Used = (ULONG)strlen(Parts[Index].Part);
            Instance = Parts[Index].Instance;
            List[0] = 1;
            List[1] = (UCHAR)Used;
            RtlCopyMemory(List + 2, Parts[Index].Part, Used);
            RtlCopyMemory(List + 2 + Used, &Instance, sizeof(Instance));
            Used += 2 + sizeof(Instance) + 5;
            Found = 1;
        }
        QcmQmiAdd(&Answer, 0x10, &Found, sizeof(Found));
        QcmQmiAdd(&Answer, 0x11, &Revision, sizeof(Revision));
        if (Found)
            QcmQmiAdd(&Answer, 0x12, List, Used);
    }
    QcmQmiSend(Link, LocalPort, RemotePort, &Answer);
}

static
VOID
QcmNotifierMessage(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG NameSize = 0, NumberSize = 0;
    const UCHAR *State, *Name, *Number;
    USHORT Transaction, Id;
    QCM_QMI Answer;
    UCHAR Kind;

    UNREFERENCED_PARAMETER(Context);

    if (!QcmQmiParse(Data, Length, &Kind, &Transaction, &Id) || Kind != QCM_INDICATION || Id != QCM_NOTIFIER_STATE)
        return;
    State = QcmQmiFind(Data, Length, 1, sizeof(ULONG), NULL);
    Name = QcmQmiFind(Data, Length, 2, 1, &NameSize);
    Number = QcmQmiFind(Data, Length, 3, sizeof(USHORT), &NumberSize);
    if (!State || !Name || !Number || NameSize > QCM_NAME_LENGTH)
        return;
    DPRINT1("qcmodem: %.*s is in state %lx\n", (int)NameSize, Name, QcmReadUlong(State));

    QcmQmiStart(&Answer, QCM_REQUEST, ++Link->Transaction, QCM_NOTIFIER_STATE_SEEN);
    QcmQmiAdd(&Answer, 1, Name, NameSize);
    QcmQmiAdd(&Answer, 2, Number, NumberSize);
    QcmQmiSend(Link, LocalPort, RemotePort, &Answer);
}

VOID
QcmNotifierArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port)
{
    UCHAR Enable = 1;
    QCM_QMI Message;

    if (!Link->NotifierLocalPort)
        return;
    QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_NOTIFIER_LISTEN);
    QcmQmiAdd(&Message, 1, &Enable, sizeof(Enable));
    QcmQmiAdd(&Message, 2, QCM_WIFI_PART, sizeof(QCM_WIFI_PART) - 1);
    QcmQmiSend(Link, Link->NotifierLocalPort, Port, &Message);
}

static
VOID
QcmFilesSendError(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_ UCHAR Error)
{
    UCHAR Message[] = { 0, QCM_FILES_ERROR, 0, Error, 0 };

    QcmRouterSend(Link, QCM_PACKET_DATA, LocalPort, RemotePort, Message, sizeof(Message));
}

static
VOID
QcmFilesEnd(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG LocalPort,
    _In_ PQCM_TRANSFER Transfer)
{
    QcmRouterClosePort(Link, LocalPort);
    ExFreePoolWithTag(Transfer, QCM_TAG);
}

/* Sends the blocks that follow the last one the modem has confirmed */
static
VOID
QcmFilesSendWindow(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG LocalPort,
    _Inout_ PQCM_TRANSFER Transfer)
{
    ULONG Last = Transfer->Length / Transfer->BlockSize + 1, Block, Offset, Bytes;
    PUCHAR Message;

    Message = ExAllocatePoolWithTag(NonPagedPool, QCM_FILES_HEADER + Transfer->BlockSize, QCM_TAG);
    if (!Message)
        return;
    for (Block = Transfer->Block + 1; Block <= Last && Block <= Transfer->Block + Transfer->Window; ++Block)
    {
        /* The last block is the first one that is not full, so it may be empty */
        Offset = (Block - 1) * Transfer->BlockSize;
        Bytes = min(Transfer->Length - Offset, Transfer->BlockSize);
        Message[0] = 0;
        Message[1] = QCM_FILES_DATA;
        Message[2] = (UCHAR)(Block >> 8);
        Message[3] = (UCHAR)Block;
        RtlCopyMemory(Message + QCM_FILES_HEADER, Transfer->Data + Offset, Bytes);
        QcmRouterSend(Link, QCM_PACKET_DATA, LocalPort, Transfer->Peer, Message, QCM_FILES_HEADER + Bytes);
    }
    ExFreePoolWithTag(Message, QCM_TAG);
}

static
VOID
QcmFilesReadMessage(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PQCM_TRANSFER Transfer = Context;
    ULONG Block;

    if (RemotePort != Transfer->Peer || Length < QCM_FILES_HEADER)
        return;
    if (Data[1] != QCM_FILES_ACK)
    {
        /* The modem also ends a transfer this way when it only wanted the size */
        QcmFilesEnd(Link, LocalPort, Transfer);
        return;
    }

    /* Block numbers have 16 bits and wrap around in large files */
    Block = (Transfer->Block & ~0xffffUL) | (Data[2] << 8) | Data[3];
    if (Block + 0x8000 < Transfer->Block)
        Block += 0x10000;
    Transfer->Block = Block;
    if (Block >= Transfer->Length / Transfer->BlockSize + 1)
        QcmFilesEnd(Link, LocalPort, Transfer);
    else
        QcmFilesSendWindow(Link, LocalPort, Transfer);
}

static
VOID
QcmFilesWriteMessage(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PQCM_TRANSFER Transfer = Context;
    UCHAR Answer[] = { 0, QCM_FILES_ACK, 0, 0 };
    ULONG Bytes = Length - QCM_FILES_HEADER;

    if (RemotePort != Transfer->Peer || Length < QCM_FILES_HEADER)
        return;
    if (Data[1] != QCM_FILES_DATA)
    {
        QcmFilesEnd(Link, LocalPort, Transfer);
        return;
    }
    if (Transfer->Position > QCM_WRITTEN_SIZE || Bytes > QCM_WRITTEN_SIZE - Transfer->Position)
    {
        QcmFilesSendError(Link, LocalPort, RemotePort, QCM_FILES_NO_SPACE);
        QcmFilesEnd(Link, LocalPort, Transfer);
        return;
    }

    RtlCopyMemory(Transfer->Written->Data + Transfer->Position, Data + QCM_FILES_HEADER, Bytes);
    Transfer->Position += Bytes;
    Transfer->Written->Size = max(Transfer->Written->Size, Transfer->Position);
    ++Transfer->Block;
    if (Bytes < Transfer->BlockSize || Transfer->Block % Transfer->Window == 0)
    {
        Answer[2] = Data[2];
        Answer[3] = Data[3];
        QcmRouterSend(Link, QCM_PACKET_DATA, LocalPort, RemotePort, Answer, sizeof(Answer));
    }
    if (Bytes < Transfer->BlockSize)
        QcmFilesEnd(Link, LocalPort, Transfer);
}

static
PQCM_FILE
QcmFindWritten(
    _Inout_ PQCM_LINK Link,
    _In_z_ PCSTR Name,
    _In_ BOOLEAN Create)
{
    PQCM_FILE Free = NULL, File;
    ULONG Index;

    for (Index = 0; Index < QCM_WRITTEN_COUNT; ++Index)
    {
        File = &Link->Written[Index];
        if (File->Data && !strcmp(File->Name, Name))
            return File;
        if (!File->Data && !Free)
            Free = File;
    }
    if (!Create || !Free || strlen(Name) >= sizeof(Free->Name))
        return NULL;
    Free->Data = ExAllocatePoolWithTag(PagedPool, QCM_WRITTEN_SIZE, QCM_TAG);
    if (!Free->Data)
        return NULL;
    RtlZeroMemory(Free->Data, QCM_WRITTEN_SIZE);
    RtlCopyMemory(Free->Name, Name, strlen(Name) + 1);
    Free->Size = 0;
    return Free;
}

static
VOID
QcmFilesRequest(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Values[QcmOptionCount] = { 512, 1000, 0, 1, 0, 0 };
    BOOLEAN Given[QcmOptionCount] = { FALSE }, Write;
    ULONG Offset, Option, Size = 0, Used, Port;
    PCSTR Name, Texts[2] = { NULL };
    const UCHAR *Contents = NULL;
    PQCM_FILE Written;
    PQCM_TRANSFER Transfer;
    CHAR Answer[256];

    UNREFERENCED_PARAMETER(Context);

    if (Length < 6 || Data[Length - 1] || Data[0] || (Data[1] != QCM_FILES_READ && Data[1] != QCM_FILES_WRITE))
    {
        DPRINT1("qcmodem: unknown file request\n");
        return;
    }
    Write = Data[1] == QCM_FILES_WRITE;

    /* Name, mode, then pairs of an option and its value, all ending with a zero. The last byte is one. */
    Name = (PCSTR)Data + 2;
    Offset = 2 + (ULONG)strlen(Name) + 1;
    if (Offset < Length)
        Offset += (ULONG)strlen((PCSTR)Data + Offset) + 1;
    while (Offset < Length)
    {
        Texts[0] = (PCSTR)Data + Offset;
        Offset += (ULONG)strlen(Texts[0]) + 1;
        if (Offset >= Length)
            break;
        Texts[1] = (PCSTR)Data + Offset;
        Offset += (ULONG)strlen(Texts[1]) + 1;
        for (Option = 0; Option < QcmOptionCount; ++Option)
        {
            if (!_stricmp(Texts[0], QcmOptionNames[Option]))
            {
                Values[Option] = (ULONG)atoi(Texts[1]);
                Given[Option] = TRUE;
            }
        }
    }

    Written = QcmFindWritten(Link, Name, Write);
    if (Written)
    {
        Contents = Written->Data;
        Size = Written->Size;
    }
    else if (!Write)
    {
        Contents = QcmFindFile(Link, Name, &Size);
    }
    DPRINT1("qcmodem: the modem %s %s: %s, %lu bytes\n", Write ? "writes" : "reads", Name, Contents ? "ok" : "none", Size);

    Transfer = Contents ? ExAllocatePoolWithTag(NonPagedPool, sizeof(*Transfer), QCM_TAG) : NULL;
    Port = Transfer ? QcmRouterOpenPort(Link, Write ? QcmFilesWriteMessage : QcmFilesReadMessage, Transfer) : 0;
    if (!Port || !Values[QcmBlockSize] || Values[QcmBlockSize] > QCM_FILES_BLOCK_MAXIMUM)
    {
        QcmFilesSendError(Link, Port ? Port : LocalPort, RemotePort, QCM_FILES_NOT_FOUND);
        QcmRouterClosePort(Link, Port);
        if (Transfer)
            ExFreePoolWithTag(Transfer, QCM_TAG);
        return;
    }

    RtlZeroMemory(Transfer, sizeof(*Transfer));
    Transfer->Peer = RemotePort;
    Transfer->BlockSize = Values[QcmBlockSize];
    Transfer->Window = min(max(Values[QcmWindow], 1), 16);
    Transfer->Position = Values[QcmSeek];
    if (Write)
    {
        Transfer->Written = Written;
        if (!Transfer->Position)
            Written->Size = 0;
    }
    else
    {
        Transfer->Position = min(Transfer->Position, Size);
        Transfer->Data = Contents + Transfer->Position;
        Transfer->Length = Size - Transfer->Position;
        if (Values[QcmReadSize])
            Transfer->Length = min(Transfer->Length, Values[QcmReadSize]);
        Values[QcmTotalSize] = Size;
    }
    Values[QcmWindow] = Transfer->Window;

    if (Texts[1])
    {
        Answer[0] = 0;
        Answer[1] = QCM_FILES_OPTIONS_OK;
        for (Used = 2, Option = 0; Option < QcmOptionCount; ++Option)
        {
            if (Given[Option])
                Used += sprintf(Answer + Used, "%s%c%lu", QcmOptionNames[Option], 0, Values[Option]) + 1;
        }
        QcmRouterSend(Link, QCM_PACKET_DATA, Port, RemotePort, Answer, Used);
    }
    else if (Write)
    {
        UCHAR Start[] = { 0, QCM_FILES_ACK, 0, 0 };

        QcmRouterSend(Link, QCM_PACKET_DATA, Port, RemotePort, Start, sizeof(Start));
    }
    else
    {
        QcmFilesSendWindow(Link, Port, Transfer);
    }
}

VOID
QcmRegistryOffer(
    _Inout_ PQCM_LINK Link)
{
    QcmRouterOffer(Link, QCM_SERVICE_REGISTRY, QCM_INSTANCE_REGISTRY, QcmRouterOpenPort(Link, QcmRegistryRequest, NULL));
}

VOID
QcmModemServiceArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Service,
    _In_ ULONG Instance,
    _In_ ULONG Port)
{
    if (Service == QCM_SERVICE_ENGINE)
        QcmEngineArrived(Link, Port);
    QcmCellArrived(Link, Service, Port);
    if (Service != QCM_SERVICE_ENGINE)
        QcmServiceArrived(Link, Service, Instance, Port);
}

VOID
QcmServicesStart(
    _Inout_ PQCM_LINK Link)
{
    /* The modem starts the parts that need these services as soon as they are offered */
    if (Link->NotifierLocalPort)
        return;
    Link->NotifierLocalPort = QcmRouterOpenPort(Link, QcmNotifierMessage, NULL);
    QcmRouterOffer(Link, QCM_SERVICE_STORAGE, QCM_INSTANCE_STORAGE, QcmRouterOpenPort(Link, QcmStorageRequest, NULL));
    QcmRegistryOffer(Link);
    QcmRouterOffer(Link, QCM_SERVICE_FILES, QCM_INSTANCE_FILES, QcmRouterOpenPort(Link, QcmFilesRequest, NULL));
    QcmEngineOffer(Link);
    QcmCellOffer(Link);
}

VOID
QcmServicesStop(
    _Inout_ PQCM_LINK Link)
{
    ULONG Index;

    for (Index = 0; Index < QCM_PORT_COUNT; ++Index)
    {
        if (Link->Ports[Index].Routine == QcmFilesReadMessage || Link->Ports[Index].Routine == QcmFilesWriteMessage)
            ExFreePoolWithTag(Link->Ports[Index].Context, QCM_TAG);
        Link->Ports[Index].Routine = NULL;
    }
    for (Index = 0; Index < QCM_WRITTEN_COUNT; ++Index)
    {
        if (Link->Written[Index].Data)
            ExFreePoolWithTag(Link->Written[Index].Data, QCM_TAG);
        Link->Written[Index].Data = NULL;
    }
    Link->NotifierLocalPort = 0;
    if (Link->Cell.Enabled)
        QcmCellStop(Link);
}
