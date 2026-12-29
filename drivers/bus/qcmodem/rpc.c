/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Remote calls of the audio processor: its sensor programs read their settings this way
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

/* Fixed modules of the other side: the one that opens others, the one that starts and joins programs, and the one that hands over its calls */
#define QCM_RPC_MODULE_MODULES      0
#define QCM_RPC_MODULE_PROGRAMS     1
#define QCM_RPC_MODULE_LISTENER     3
#define QCM_RPC_PROGRAMS_JOIN       0
#define QCM_RPC_LISTENER_START      3
#define QCM_RPC_LISTENER_NEXT       4
#define QCM_RPC_PROGRAM_SENSORS     2
#define QCM_RPC_OWNER               1

#define QCM_RPC_SCALARS(Method, In, Out) (((ULONG)(Method) << 24) | ((ULONG)(In) << 16) | ((ULONG)(Out) << 8))
#define QCM_RPC_METHOD(Scalars)     (((Scalars) >> 24) & 0x1f)
#define QCM_RPC_IN(Scalars)         (((Scalars) >> 16) & 0xff)
#define QCM_RPC_OUT(Scalars)        (((Scalars) >> 8) & 0xff)
#define QCM_RPC_HANDLES(Scalars)    ((Scalars) & 0xff)
/* The method is in the first argument */
#define QCM_RPC_METHOD_LONG         31

/* The programs may need a moment before they can be joined */
#define QCM_RPC_ATTEMPTS            100
#define QCM_RPC_PAUSE               100

#define QCM_RPC_ARGUMENTS           16
#define QCM_RPC_CALL_SIZE           0x1000
#define QCM_RPC_IN_OFFSET           QCM_RPC_CALL_SIZE
#define QCM_RPC_OUT_OFFSET          (QCM_RPC_CALL_SIZE + QCM_RPC_BUFFER_SIZE)
#define QCM_RPC_VALUES              0x800
#define QCM_RPC_VALUE_SIZE          0x40
#define QCM_RPC_VALUE(Index)        (QCM_RPC_VALUES + (Index) * QCM_RPC_VALUE_SIZE)
#define QCM_RPC_OWN_ARGUMENTS       4

/* Modules of this side. The first one does what its counterpart of the other side does. */
#define QCM_RPC_OUR_FILES           1
#define QCM_RPC_MODULES_OPEN        0
#define QCM_RPC_MODULES_CLOSE       1
#define QCM_RPC_DEFAULT_REGISTER    0

#define QCM_RPC_FILES_OPEN          0
#define QCM_RPC_FILES_FLUSH         2
#define QCM_RPC_FILES_CLOSE         3
#define QCM_RPC_FILES_READ          4
#define QCM_RPC_FILES_WRITE         5
#define QCM_RPC_FILES_TELL          8
#define QCM_RPC_FILES_SEEK          9
#define QCM_RPC_FILES_SIZE          10
#define QCM_RPC_FILES_REWIND        11
#define QCM_RPC_FILES_AT_END        12
#define QCM_RPC_FILES_ERROR         13
#define QCM_RPC_FILES_CLEAR_ERROR   14
#define QCM_RPC_FILES_OPEN_IN       19
#define QCM_RPC_FILES_EXISTS        22
#define QCM_RPC_FILES_SYNC          23
#define QCM_RPC_FILES_REMOVE        24
#define QCM_RPC_FILES_OPEN_FOLDER   26
#define QCM_RPC_FILES_CLOSE_FOLDER  27
#define QCM_RPC_FILES_READ_FOLDER   28
#define QCM_RPC_FILES_MAKE_FOLDER   29
#define QCM_RPC_FILES_STATE         31

#define QCM_RPC_OK                  0
#define QCM_RPC_FAILED              1
#define QCM_RPC_NOT_FOUND           2
#define QCM_RPC_BAD_PARAMETER       14
#define QCM_RPC_UNSUPPORTED         20

#define QCM_RPC_ENTRY_NAME          255
#define QCM_RPC_MODE_FILE           0100644
#define QCM_RPC_MODE_FOLDER         0040755

typedef struct _QCM_RPC_MESSAGE
{
    ULONG Owner;
    ULONG Thread;
    ULONG64 Number;
    ULONG Module;
    ULONG Scalars;
    ULONG64 Address;
    ULONG64 Size;
} QCM_RPC_MESSAGE;

/* An argument of a call to the other side, in the shared memory */
typedef struct _QCM_RPC_PLACE
{
    ULONG Offset;
    ULONG Length;
} QCM_RPC_PLACE, *PQCM_RPC_PLACE;

typedef struct _QCM_RPC_ARGUMENT
{
    PUCHAR Data;
    ULONG Length;
} QCM_RPC_ARGUMENT, *PQCM_RPC_ARGUMENT;

typedef struct _QCM_RPC_ENTRY
{
    ULONG Number;
    CHAR Name[QCM_RPC_ENTRY_NAME + 1];
    ULONG AtEnd;
} QCM_RPC_ENTRY;

typedef struct _QCM_RPC_STATE
{
    ULONG64 StructureSize;
    ULONG64 Device;
    ULONG64 Number;
    ULONG Mode;
    ULONG Links;
    ULONG64 RealDevice;
    ULONG64 Size;
    LONG64 Times[6];
} QCM_RPC_STATE;

C_ASSERT(sizeof(QCM_RPC_MESSAGE) == 40);
C_ASSERT(sizeof(QCM_RPC_ENTRY) == 264);
C_ASSERT(sizeof(QCM_RPC_STATE) == 96);

/*
 * The memory of a call starts with the address and length of each argument, then how many pages each has and which are the first,
 * then the pages. The values follow in the same page. The call for the next request has two buffers besides its values.
 */
static
VOID
QcmRpcSend(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Module,
    _In_ ULONG Scalars,
    _In_reads_opt_(QCM_RPC_IN(Scalars) + QCM_RPC_OUT(Scalars)) const QCM_RPC_PLACE *Places)
{
    PQCM_RPC Rpc = Link->Rpc;
    ULONG64 Physical = Rpc->Memory.Physical | Rpc->AddressBits;
    ULONG64 Table[QCM_RPC_VALUES / sizeof(ULONG64)] = { 0 };
    ULONG Count = QCM_RPC_IN(Scalars) + QCM_RPC_OUT(Scalars), Index, Offset, Length;
    QCM_RPC_MESSAGE Message = { 0 };
    PULONG Pieces = (PULONG)&Table[2 * Count];
    ULONG64 *Pages = &Table[3 * Count];

    C_ASSERT(5 * QCM_RPC_OWN_ARGUMENTS * sizeof(ULONG64) <= QCM_RPC_VALUES);
    ASSERT(Count <= QCM_RPC_OWN_ARGUMENTS && (!Count || Places));
    for (Index = 0; Index < Count; ++Index)
    {
        Offset = Places[Index].Offset;
        Length = Places[Index].Length;
        ASSERT(Offset >= QCM_RPC_VALUES && Offset + Length <= QCM_RPC_MEMORY_SIZE);
        Table[2 * Index] = Physical + Offset;
        Table[2 * Index + 1] = Length;
        Pieces[2 * Index] = Length != 0;
        Pieces[2 * Index + 1] = Index;
        Pages[2 * Index] = Physical + (Offset & ~(PAGE_SIZE - 1));
        Pages[2 * Index + 1] = Length ? ALIGN_UP_BY(Length + (Offset & (PAGE_SIZE - 1)), PAGE_SIZE) : 0;
    }
    QcmCopy(Rpc->Memory.Address, Table, sizeof(Table));
    KeMemoryBarrier();

    ++Rpc->Number;
    /* Joining is asked for by the system itself, and the owner that joins is its argument */
    Message.Owner = Module == QCM_RPC_MODULE_PROGRAMS ? 0 : QCM_RPC_OWNER;
    Message.Thread = QCM_RPC_OWNER;
    Message.Number = ((ULONG64)(Rpc->Number & 0xff) << 4) | QCM_RPC_PROGRAM_SENSORS;
    Message.Module = Module;
    Message.Scalars = Scalars;
    if (Count)
    {
        Message.Address = Physical;
        Message.Size = QCM_RPC_CALL_SIZE;
    }
    if (NT_SUCCESS(QcmLinkQueue(Link, QCM_CHANNEL_RPC, &Message, sizeof(Message), NULL, 0)))
        return;
    DPRINT1("qcmodem: the sensors stop, no memory for a call\n");
    Rpc->Step = QcmRpcFailed;
}

static
VOID
QcmRpcJoinPrograms(
    _Inout_ PQCM_LINK Link)
{
    static const QCM_RPC_PLACE Place = { QCM_RPC_VALUE(0), sizeof(ULONG) };
    ULONG Owner = QCM_RPC_OWNER;

    QcmCopy(Link->Rpc->Memory.Address + QCM_RPC_VALUE(0), &Owner, sizeof(Owner));
    QcmRpcSend(Link, QCM_RPC_MODULE_PROGRAMS, QCM_RPC_SCALARS(QCM_RPC_PROGRAMS_JOIN, 1, 0), &Place);
}

/* Programs that nobody here has started send their calls to the owner that registers with this module */
static
VOID
QcmRpcOpenDefault(
    _Inout_ PQCM_LINK Link)
{
    static const CHAR Name[] = "adsp_default_listener";
    static const ULONG Lengths[2] = { sizeof(Name), QCM_RPC_VALUE_SIZE };
    static const QCM_RPC_PLACE Places[4] =
    {
        { QCM_RPC_VALUE(0), sizeof(Lengths) },
        { QCM_RPC_VALUE(1), sizeof(Name) },
        { QCM_RPC_VALUE(2), 2 * sizeof(ULONG) },
        { QCM_RPC_VALUE(3), QCM_RPC_VALUE_SIZE }
    };

    C_ASSERT(sizeof(Name) <= QCM_RPC_VALUE_SIZE);
    QcmCopy(Link->Rpc->Memory.Address + QCM_RPC_VALUE(0), Lengths, sizeof(Lengths));
    QcmCopy(Link->Rpc->Memory.Address + QCM_RPC_VALUE(1), Name, sizeof(Name));
    QcmRpcSend(Link, QCM_RPC_MODULE_MODULES, QCM_RPC_SCALARS(QCM_RPC_MODULES_OPEN, 2, 2), Places);
}

/* Gives the result of the last call from the other side and waits for the next one */
static
VOID
QcmRpcNext(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Call,
    _In_ ULONG Result,
    _In_ ULONG AnswerLength)
{
    ULONG Values[4] = { Call, Result, AnswerLength, QCM_RPC_BUFFER_SIZE };
    QCM_RPC_PLACE Places[4] =
    {
        { QCM_RPC_VALUE(0), sizeof(Values) },
        { QCM_RPC_OUT_OFFSET, AnswerLength },
        { QCM_RPC_VALUE(1), 4 * sizeof(ULONG) },
        { QCM_RPC_IN_OFFSET, QCM_RPC_BUFFER_SIZE }
    };

    QcmCopy(Link->Rpc->Memory.Address + QCM_RPC_VALUE(0), Values, sizeof(Values));
    QcmRpcSend(Link, QCM_RPC_MODULE_LISTENER, QCM_RPC_SCALARS(QCM_RPC_LISTENER_NEXT, 2, 2), Places);
}

/* The settings are found by what follows this in their path. The start of the path differs between firmware versions. */
static
PCSTR
QcmRpcFindName(
    _In_z_ PCSTR Path)
{
    static const CHAR Folder[] = "/sensors/registry";
    PCSTR Name = strstr(Path, Folder);

    if (!Name)
        return NULL;
    Name += sizeof(Folder) - 1;
    if (*Name && *Name != '/')
        return NULL;
    while (*Name == '/')
        ++Name;
    return Name;
}

static
PQCM_FILE
QcmRpcFindFile(
    _In_ PQCM_RPC Rpc,
    _In_z_ PCSTR Name)
{
    ULONG Index;

    for (Index = 0; Index < QCM_RPC_FILE_COUNT; ++Index)
    {
        if (Rpc->Files[Index].Name[0] && !strcmp(Rpc->Files[Index].Name, Name))
            return &Rpc->Files[Index];
    }
    return NULL;
}

NTSTATUS
QcmRpcAddFile(
    _Inout_ PQCM_RPC Rpc,
    _In_z_ PCSTR Name,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size)
{
    PQCM_FILE File = QcmRpcFindFile(Rpc, Name);
    PUCHAR Copy;
    ULONG Index;

    if (!*Name || strlen(Name) >= QCM_NAME_LENGTH || Size > QCM_RPC_FILE_LIMIT)
        return STATUS_INVALID_PARAMETER;
    for (Index = 0; Index < QCM_RPC_FILE_COUNT && !File; ++Index)
    {
        if (!Rpc->Files[Index].Name[0])
            File = &Rpc->Files[Index];
    }
    if (!File)
        return STATUS_INSUFFICIENT_RESOURCES;
    Copy = ExAllocatePoolWithTag(NonPagedPool, Size + 1, QCM_TAG);
    if (!Copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Copy, Data, Size);
    if (File->Data)
        ExFreePoolWithTag(File->Data, QCM_TAG);
    strcpy(File->Name, Name);
    File->Data = Copy;
    File->Size = Size;
    return STATUS_SUCCESS;
}

VOID
QcmRpcFreeFiles(
    _Inout_ PQCM_RPC Rpc)
{
    ULONG Index;

    for (Index = 0; Index < QCM_RPC_FILE_COUNT; ++Index)
    {
        if (Rpc->Files[Index].Data)
            ExFreePoolWithTag(Rpc->Files[Index].Data, QCM_TAG);
    }
    RtlZeroMemory(Rpc->Files, sizeof(Rpc->Files));
    RtlZeroMemory(Rpc->Opened, sizeof(Rpc->Opened));
}

static
ULONG
QcmRpcValue(
    _In_ const QCM_RPC_ARGUMENT *Argument,
    _In_ ULONG Index)
{
    ULONG Value;

    ASSERT((Index + 1) * sizeof(ULONG) <= Argument->Length);
    RtlCopyMemory(&Value, Argument->Data + Index * sizeof(ULONG), sizeof(Value));
    return Value;
}

static
PCSTR
QcmRpcText(
    _In_ const QCM_RPC_ARGUMENT *Argument)
{
    if (!Argument->Length || Argument->Data[Argument->Length - 1])
        return NULL;
    return (PCSTR)Argument->Data;
}

static
ULONG
QcmRpcAnswer(
    _In_ const QCM_RPC_ARGUMENT *Argument,
    _In_reads_bytes_(Length) const VOID *Value,
    _In_ ULONG Length)
{
    if (Argument->Length < Length)
        return QCM_RPC_BAD_PARAMETER;
    RtlCopyMemory(Argument->Data, Value, Length);
    return QCM_RPC_OK;
}

static
ULONG
QcmRpcFindModule(
    _In_ const QCM_RPC_ARGUMENT *In,
    _In_ const QCM_RPC_ARGUMENT *Out)
{
    PCSTR Name = QcmRpcText(&In[1]);
    ULONG Values[2] = { QCM_RPC_OUR_FILES, 0 };

    if (!Name)
        return QCM_RPC_BAD_PARAMETER;
    DPRINT("qcmodem: the sensors open module %s\n", Name);
    if (strcmp(Name, "apps_std"))
        return QCM_RPC_UNSUPPORTED;
    return QcmRpcAnswer(&Out[0], Values, sizeof(Values));
}

static
ULONG
QcmRpcOpen(
    _Inout_ PQCM_RPC Rpc,
    _In_opt_z_ PCSTR Path,
    _In_opt_z_ PCSTR Mode,
    _In_ const QCM_RPC_ARGUMENT *Out)
{
    PCSTR Name = Path ? QcmRpcFindName(Path) : NULL;
    PQCM_FILE File;
    ULONG Index;

    if (!Path || !Mode)
        return QCM_RPC_BAD_PARAMETER;
    DPRINT("qcmodem: the sensors open %s, %s\n", Path, Mode);
    if (!Name || !*Name)
        return QCM_RPC_NOT_FOUND;
    File = QcmRpcFindFile(Rpc, Name);
    if (*Mode == 'w' || (*Mode == 'a' && !File))
    {
        if (!NT_SUCCESS(QcmRpcAddFile(Rpc, Name, "", 0)))
            return QCM_RPC_FAILED;
        File = QcmRpcFindFile(Rpc, Name);
    }
    if (!File)
        return QCM_RPC_NOT_FOUND;
    for (Index = 0; Index < QCM_RPC_OPEN_COUNT && Rpc->Opened[Index].File; ++Index)
        ;
    if (Index == QCM_RPC_OPEN_COUNT)
        return QCM_RPC_FAILED;
    Rpc->Opened[Index].File = File;
    Rpc->Opened[Index].Position = (*Mode == 'a') ? File->Size : 0;
    ++Index;
    return QcmRpcAnswer(Out, &Index, sizeof(Index));
}

/* Changes stay in memory. TODO: write what the sensors learn, such as the state of the compass, to the disk */
static
ULONG
QcmRpcWrite(
    _Inout_ PQCM_RPC_OPENED Opened,
    _In_ const QCM_RPC_ARGUMENT *In,
    _In_ const QCM_RPC_ARGUMENT *Out)
{
    ULONG Values[2] = { In->Length, 0 }, End;
    PQCM_FILE File = Opened->File;
    PUCHAR Data;

    if (Opened->Position > QCM_RPC_FILE_LIMIT || In->Length > QCM_RPC_FILE_LIMIT - Opened->Position)
        return QCM_RPC_FAILED;
    End = Opened->Position + In->Length;
    if (End > File->Size)
    {
        Data = ExAllocatePoolWithTag(NonPagedPool, End + 1, QCM_TAG);
        if (!Data)
            return QCM_RPC_FAILED;
        RtlZeroMemory(Data, End + 1);
        RtlCopyMemory(Data, File->Data, File->Size);
        ExFreePoolWithTag(File->Data, QCM_TAG);
        File->Data = Data;
        File->Size = End;
    }
    RtlCopyMemory(File->Data + Opened->Position, In->Data, In->Length);
    Opened->Position = End;
    return QcmRpcAnswer(Out, Values, sizeof(Values));
}

static
ULONG
QcmRpcSeek(
    _Inout_ PQCM_RPC_OPENED Opened,
    _In_ LONG Distance,
    _In_ ULONG From)
{
    LONG64 Position = Distance;

    if (From == 1)
        Position += Opened->Position;
    else if (From == 2)
        Position += Opened->File->Size;
    else if (From)
        return QCM_RPC_BAD_PARAMETER;
    if (Position < 0 || Position > QCM_RPC_FILE_LIMIT)
        return QCM_RPC_BAD_PARAMETER;
    Opened->Position = (ULONG)Position;
    return QCM_RPC_OK;
}

static
BOOLEAN
QcmRpcIsFolder(
    _In_z_ PCSTR Name)
{
    return !*Name || !strcmp(Name, "registry") || !strcmp(Name, "config");
}

static
ULONG
QcmRpcOpenFolder(
    _Inout_ PQCM_RPC Rpc,
    _In_opt_z_ PCSTR Path,
    _In_ const QCM_RPC_ARGUMENT *Out)
{
    PCSTR Name = Path ? QcmRpcFindName(Path) : NULL;
    ULONG64 Number = 1;

    if (!Path)
        return QCM_RPC_BAD_PARAMETER;
    DPRINT("qcmodem: the sensors open folder %s\n", Path);
    if (!Name || !*Name || !QcmRpcIsFolder(Name))
        return QCM_RPC_NOT_FOUND;
    strcpy(Rpc->Folder, Name);
    strcat(Rpc->Folder, "/");
    Rpc->FolderNext = 0;
    return QcmRpcAnswer(Out, &Number, sizeof(Number));
}

static
ULONG
QcmRpcReadFolder(
    _Inout_ PQCM_RPC Rpc,
    _In_ const QCM_RPC_ARGUMENT *Out)
{
    ULONG Length = (ULONG)strlen(Rpc->Folder);
    QCM_RPC_ENTRY Entry = { 0 };
    PCSTR Name;

    Entry.AtEnd = TRUE;
    while (Rpc->FolderNext < QCM_RPC_FILE_COUNT && Entry.AtEnd)
    {
        Name = Rpc->Files[Rpc->FolderNext++].Name;
        if (strncmp(Name, Rpc->Folder, Length))
            continue;
        Entry.Number = Rpc->FolderNext;
        strcpy(Entry.Name, Name + Length);
        Entry.AtEnd = FALSE;
    }
    return QcmRpcAnswer(Out, &Entry, sizeof(Entry));
}

static
ULONG
QcmRpcState(
    _Inout_ PQCM_RPC Rpc,
    _In_opt_z_ PCSTR Path,
    _In_ const QCM_RPC_ARGUMENT *Out)
{
    PCSTR Name = Path ? QcmRpcFindName(Path) : NULL;
    QCM_RPC_STATE State = { 0 };
    PQCM_FILE File;

    if (!Path)
        return QCM_RPC_BAD_PARAMETER;
    if (!Name)
        return QCM_RPC_NOT_FOUND;
    File = QcmRpcFindFile(Rpc, Name);
    if (!File && !QcmRpcIsFolder(Name))
        return QCM_RPC_NOT_FOUND;
    State.StructureSize = sizeof(State);
    State.Mode = File ? QCM_RPC_MODE_FILE : QCM_RPC_MODE_FOLDER;
    State.Links = 1;
    State.Size = File ? File->Size : 0;
    return QcmRpcAnswer(Out, &State, sizeof(State));
}

static
ULONG
QcmRpcFileCall(
    _Inout_ PQCM_RPC Rpc,
    _In_ ULONG Method,
    _In_ const QCM_RPC_ARGUMENT *In,
    _In_ const QCM_RPC_ARGUMENT *Out)
{
    ULONG Number = QcmRpcValue(&In[0], 0), Values[2] = { 0 };
    PQCM_RPC_OPENED Opened = NULL;
    PCSTR Name;
    ULONG64 Size;
    UCHAR Exists;

    if (Number && Number <= QCM_RPC_OPEN_COUNT && Rpc->Opened[Number - 1].File)
        Opened = &Rpc->Opened[Number - 1];
    switch (Method)
    {
        case QCM_RPC_FILES_CLOSE:
        case QCM_RPC_FILES_READ:
        case QCM_RPC_FILES_WRITE:
        case QCM_RPC_FILES_TELL:
        case QCM_RPC_FILES_SEEK:
        case QCM_RPC_FILES_SIZE:
        case QCM_RPC_FILES_REWIND:
        case QCM_RPC_FILES_AT_END:
            if (!Opened)
                return QCM_RPC_BAD_PARAMETER;
            break;
    }
    switch (Method)
    {
        case QCM_RPC_FILES_OPEN:
            return QcmRpcOpen(Rpc, QcmRpcText(&In[1]), QcmRpcText(&In[2]), &Out[0]);
        case QCM_RPC_FILES_OPEN_IN:
            /* TODO: look into the folders that the variable names. The sensors only use whole paths. */
            return QcmRpcOpen(Rpc, QcmRpcText(&In[3]), QcmRpcText(&In[4]), &Out[0]);
        case QCM_RPC_FILES_CLOSE:
            Opened->File = NULL;
            return QCM_RPC_OK;
        case QCM_RPC_FILES_READ:
            if (Opened->Position < Opened->File->Size)
                Values[0] = min(Opened->File->Size - Opened->Position, Out[1].Length);
            RtlCopyMemory(Out[1].Data, Opened->File->Data + (Values[0] ? Opened->Position : 0), Values[0]);
            Opened->Position += Values[0];
            Values[1] = Values[0] < Out[1].Length;
            return QcmRpcAnswer(&Out[0], Values, sizeof(Values));
        case QCM_RPC_FILES_WRITE:
            return QcmRpcWrite(Opened, &In[1], &Out[0]);
        case QCM_RPC_FILES_TELL:
            return QcmRpcAnswer(&Out[0], &Opened->Position, sizeof(ULONG));
        case QCM_RPC_FILES_SEEK:
            if (In[0].Length < 3 * sizeof(ULONG))
                return QCM_RPC_BAD_PARAMETER;
            return QcmRpcSeek(Opened, (LONG)QcmRpcValue(&In[0], 1), QcmRpcValue(&In[0], 2));
        case QCM_RPC_FILES_SIZE:
            Size = Opened->File->Size;
            return QcmRpcAnswer(&Out[0], &Size, sizeof(Size));
        case QCM_RPC_FILES_REWIND:
            Opened->Position = 0;
            return QCM_RPC_OK;
        case QCM_RPC_FILES_AT_END:
            Values[0] = Opened->Position >= Opened->File->Size;
            return QcmRpcAnswer(&Out[0], Values, sizeof(ULONG));
        case QCM_RPC_FILES_ERROR:
            return QcmRpcAnswer(&Out[0], Values, sizeof(ULONG));
        case QCM_RPC_FILES_FLUSH:
        case QCM_RPC_FILES_SYNC:
        case QCM_RPC_FILES_CLEAR_ERROR:
        case QCM_RPC_FILES_CLOSE_FOLDER:
            return QCM_RPC_OK;
        case QCM_RPC_FILES_EXISTS:
            Name = QcmRpcText(&In[1]);
            Name = Name ? QcmRpcFindName(Name) : NULL;
            Exists = Name && (QcmRpcIsFolder(Name) || QcmRpcFindFile(Rpc, Name));
            return QcmRpcAnswer(&Out[0], &Exists, sizeof(Exists));
        case QCM_RPC_FILES_OPEN_FOLDER:
            return QcmRpcOpenFolder(Rpc, QcmRpcText(&In[1]), &Out[0]);
        case QCM_RPC_FILES_READ_FOLDER:
            return QcmRpcReadFolder(Rpc, &Out[0]);
        case QCM_RPC_FILES_MAKE_FOLDER:
            Name = QcmRpcText(&In[1]);
            Name = Name ? QcmRpcFindName(Name) : NULL;
            return Name && QcmRpcIsFolder(Name) ? QCM_RPC_OK : QCM_RPC_FAILED;
        case QCM_RPC_FILES_STATE:
            return QcmRpcState(Rpc, QcmRpcText(&In[1]), &Out[0]);
    }
    DPRINT1("qcmodem: the sensors use file call %lu\n", Method);
    return QCM_RPC_UNSUPPORTED;
}

/* The least each call has: values and texts it gives, and what it takes */
static
BOOLEAN
QcmRpcHasArguments(
    _In_ ULONG Module,
    _In_ ULONG Method,
    _In_ ULONG InCount,
    _In_ ULONG OutCount)
{
    ULONG In = 1, Out = 1;

    if (Module == QCM_RPC_MODULE_MODULES)
        return InCount >= (Method == QCM_RPC_MODULES_OPEN ? 2u : 1u) && OutCount >= 1;
    switch (Method)
    {
        case QCM_RPC_FILES_OPEN:
            In = 3;
            break;
        case QCM_RPC_FILES_OPEN_IN:
            In = 5;
            break;
        case QCM_RPC_FILES_READ:
            Out = 2;
            break;
        case QCM_RPC_FILES_WRITE:
        case QCM_RPC_FILES_EXISTS:
        case QCM_RPC_FILES_OPEN_FOLDER:
        case QCM_RPC_FILES_STATE:
            In = 2;
            break;
        case QCM_RPC_FILES_MAKE_FOLDER:
            In = 2;
            Out = 0;
            break;
        case QCM_RPC_FILES_TELL:
        case QCM_RPC_FILES_SIZE:
        case QCM_RPC_FILES_AT_END:
        case QCM_RPC_FILES_ERROR:
        case QCM_RPC_FILES_READ_FOLDER:
            break;
        default:
            Out = 0;
            break;
    }
    return InCount >= In && OutCount >= Out;
}

/* Takes the arguments apart, answers the call into Reply, and returns its result. Everything in the request is checked: it comes from the other side. */
ULONG
QcmRpcHandle(
    _Inout_ PQCM_RPC Rpc,
    _In_ ULONG Module,
    _In_ ULONG Scalars,
    _In_reads_bytes_(Length) PUCHAR Request,
    _In_ ULONG Length,
    _Out_writes_bytes_(QCM_RPC_BUFFER_SIZE) PUCHAR Reply,
    _Out_ PULONG ReplyLength)
{
    QCM_RPC_ARGUMENT Arguments[QCM_RPC_ARGUMENTS];
    ULONG InCount = QCM_RPC_IN(Scalars), Count = InCount + QCM_RPC_OUT(Scalars), Method = QCM_RPC_METHOD(Scalars);
    ULONG Index, Position = 0, Used = 0, Size;

    *ReplyLength = 0;
    if (Count > QCM_RPC_ARGUMENTS || QCM_RPC_HANDLES(Scalars))
        return QCM_RPC_BAD_PARAMETER;
    for (Index = 0; Index < Count; ++Index)
    {
        if (Position > Length || Length - Position < sizeof(ULONG))
            return QCM_RPC_BAD_PARAMETER;
        RtlCopyMemory(&Size, Request + Position, sizeof(Size));
        Position += sizeof(ULONG);
        if (Index < InCount)
        {
            if (Size)
                Position = ALIGN_UP_BY(Position, 8);
            if (Position > Length || Size > Length - Position)
                return QCM_RPC_BAD_PARAMETER;
            Arguments[Index].Data = Request + Position;
            Position += Size;
        }
        else
        {
            if (Used > QCM_RPC_BUFFER_SIZE - 2 * sizeof(ULONG64))
                return QCM_RPC_BAD_PARAMETER;
            RtlZeroMemory(Reply + Used, 2 * sizeof(ULONG64));
            RtlCopyMemory(Reply + Used, &Size, sizeof(Size));
            Used += sizeof(ULONG);
            if (Size)
                Used = ALIGN_UP_BY(Used, 8);
            if (Size > QCM_RPC_BUFFER_SIZE - Used)
                return QCM_RPC_BAD_PARAMETER;
            Arguments[Index].Data = Reply + Used;
            RtlZeroMemory(Reply + Used, Size);
            Used += Size;
        }
        Arguments[Index].Length = Size;
    }
    *ReplyLength = Used;
    if (!InCount || Arguments[0].Length < sizeof(ULONG))
        return QCM_RPC_BAD_PARAMETER;
    if (Method == QCM_RPC_METHOD_LONG)
        Method = QcmRpcValue(&Arguments[0], 0);
    if (!QcmRpcHasArguments(Module, Method, InCount, Count - InCount))
        return QCM_RPC_BAD_PARAMETER;
    if (Module == QCM_RPC_OUR_FILES)
        return QcmRpcFileCall(Rpc, Method, Arguments, Arguments + InCount);
    if (Module == QCM_RPC_MODULE_MODULES && Method == QCM_RPC_MODULES_OPEN)
        return QcmRpcFindModule(Arguments, Arguments + InCount);
    if (Module == QCM_RPC_MODULE_MODULES && Method == QCM_RPC_MODULES_CLOSE)
        return QCM_RPC_OK;
    DPRINT1("qcmodem: the sensors call method %lu of module %lu\n", Method, Module);
    return QCM_RPC_UNSUPPORTED;
}

static
VOID
QcmRpcServe(
    _Inout_ PQCM_LINK Link)
{
    PQCM_RPC Rpc = Link->Rpc;
    ULONG Values[4], ReplyLength = 0, Result = QCM_RPC_BAD_PARAMETER;

    /* The number of the call, the module, the method with its arguments, and their size */
    KeMemoryBarrier();
    QcmCopy((PUCHAR)Values, Rpc->Memory.Address + QCM_RPC_VALUE(1), sizeof(Values));
    if (Values[3] <= QCM_RPC_BUFFER_SIZE)
    {
        QcmCopy(Rpc->Request, Rpc->Memory.Address + QCM_RPC_IN_OFFSET, Values[3]);
        Result = QcmRpcHandle(Rpc, Values[1], Values[2], Rpc->Request, Values[3], Rpc->Reply, &ReplyLength);
    }
    else
        DPRINT1("qcmodem: the sensors send %lu bytes in one call\n", Values[3]);
    if (ReplyLength)
        QcmCopy(Rpc->Memory.Address + QCM_RPC_OUT_OFFSET, Rpc->Reply, ReplyLength);
    QcmRpcNext(Link, Values[0], Result, ReplyLength);
}

VOID
QcmRpcReceive(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const ULONG *Message,
    _In_ ULONG Length)
{
    PQCM_RPC Rpc = Link->Rpc;
    ULONG Opened[2];

    if (!Rpc || Length < 3 * sizeof(ULONG) || ((Message[0] >> 4) & 0xff) != (Rpc->Number & 0xff))
    {
        DPRINT1("qcmodem: unexpected answer of the sensors, %lu bytes\n", Length);
        return;
    }
    if (Message[2] && Rpc->Step == QcmRpcJoin && Rpc->Attempts < QCM_RPC_ATTEMPTS)
    {
        DPRINT("qcmodem: the sensors cannot be joined yet, attempt %lu: %lx\n", Rpc->Attempts, Message[2]);
        Rpc->Step = QcmRpcIdle;
        return;
    }
    if (Message[2])
    {
        DPRINT1("qcmodem: the sensors refuse step %d: %lx\n", Rpc->Step, Message[2]);
        Rpc->Step = QcmRpcFailed;
        return;
    }
    switch (Rpc->Step)
    {
        case QcmRpcJoin:
            Rpc->Step = QcmRpcOpenModule;
            QcmRpcOpenDefault(Link);
            break;
        case QcmRpcOpenModule:
            QcmCopy(Opened, Rpc->Memory.Address + QCM_RPC_VALUE(2), sizeof(Opened));
            if (Opened[1])
            {
                DPRINT1("qcmodem: the sensors have no default listener: %lx\n", Opened[1]);
                Rpc->Step = QcmRpcFailed;
                break;
            }
            Rpc->Step = QcmRpcRegister;
            QcmRpcSend(Link, Opened[0], QCM_RPC_SCALARS(QCM_RPC_DEFAULT_REGISTER, 0, 0), NULL);
            break;
        case QcmRpcRegister:
            Rpc->Step = QcmRpcListen;
            QcmRpcSend(Link, QCM_RPC_MODULE_LISTENER, QCM_RPC_SCALARS(QCM_RPC_LISTENER_START, 0, 0), NULL);
            break;
        case QcmRpcListen:
            Rpc->Step = QcmRpcRunning;
            QcmRpcNext(Link, 0, MAXULONG, 0);
            break;
        case QcmRpcRunning:
            QcmRpcServe(Link);
            break;
        default:
            break;
    }
}

VOID
QcmRpcPoll(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Milliseconds)
{
    PQCM_RPC Rpc = Link->Rpc;

    /* The sensor programs can only be joined once they run, which their service shows */
    if (!Rpc || Rpc->Step != QcmRpcIdle || !Link->Channels[QCM_CHANNEL_RPC].Remote || !Link->Sensors.Port)
        return;
    if (Rpc->Attempts && Milliseconds - Rpc->Since < QCM_RPC_PAUSE)
        return;
    ASSERT(Rpc->Memory.Size >= QCM_RPC_MEMORY_SIZE);
    ++Rpc->Attempts;
    Rpc->Since = Milliseconds;
    Rpc->Step = QcmRpcJoin;
    QcmRpcJoinPrograms(Link);
}
