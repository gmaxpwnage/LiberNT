/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Files and protected storage for the secure world
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomfp.h"

#define PLAIN_OPEN                  0x202
#define PLAIN_CLOSE                 0x209
#define PLAIN_SEEK                  0x20A
#define PLAIN_HANDLE                3
#define PLAIN_FROM_END              2

#define FILE_PATH_SIZE              0x100
#define FILE_OPERATION_LIMIT        12
#define FILE_READ                   0
#define FILE_WRITE                  1
#define FILE_REMOVE                 2
#define FILE_ERROR_MISSING          2
#define FILE_ERROR_DENIED           13
#define FILE_ERROR_FULL             28

#define PROTECTED_READ              0x102
#define PROTECTED_WRITE             0x103
#define PROTECTED_DATA_OFFSET       0x14

typedef struct _QFP_FILE_REQUEST
{
    ULONG Operation;
    CHAR Path[FILE_PATH_SIZE];
    ULONG Offset;
    ULONG Length;
    ULONG Flags;
    UCHAR Data[ANYSIZE_ARRAY];
} QFP_FILE_REQUEST, *PQFP_FILE_REQUEST;

typedef struct _QFP_FILE_ANSWER
{
    ULONG Operation;
    ULONG Error;
    ULONG Count;
    UCHAR Data[ANYSIZE_ARRAY];
} QFP_FILE_ANSWER, *PQFP_FILE_ANSWER;

typedef struct _QFP_PROTECTED_MESSAGE
{
    ULONG Operation;
    ULONG Count;
    ULONG Length;
    ULONG Offset;
    ULONG Reserved;
    ULONG PerTransfer;
} QFP_PROTECTED_MESSAGE, *PQFP_PROTECTED_MESSAGE;

C_ASSERT(FIELD_OFFSET(QFP_FILE_REQUEST, Data) == 0x110);
C_ASSERT(FIELD_OFFSET(QFP_FILE_ANSWER, Data) == 0xC);
C_ASSERT(FIELD_OFFSET(QFP_PROTECTED_MESSAGE, PerTransfer) == 0x14);

static
BOOLEAN
QfpIsDatabase(
    _In_reads_(FILE_PATH_SIZE) const CHAR *Path)
{
    return !memcmp(Path, QFP_DATABASE_PATH, sizeof(QFP_DATABASE_PATH));
}

static
VOID
QfpServePlainFile(
    _In_ PQFP_CLIENT Client,
    _Inout_ PULONG Message)
{
    LONG Result = -1;

    if (Message[0] == PLAIN_OPEN && Client->DatabaseSize && QfpIsDatabase((const CHAR *)&Message[1]))
        Result = PLAIN_HANDLE;
    else if (Message[0] == PLAIN_CLOSE && Message[1] == PLAIN_HANDLE)
        Result = 0;
    else if (Message[0] == PLAIN_SEEK && Message[1] == PLAIN_HANDLE && !Message[2])
        Result = Message[3] == PLAIN_FROM_END ? (LONG)Client->DatabaseSize : 0;
    Message[1] = (ULONG)Result;
}

static
VOID
QfpServeFile(
    _In_ PQFP_CLIENT Client,
    _Inout_ PVOID Message)
{
    PQFP_FILE_REQUEST Request = Message;
    PQFP_FILE_ANSWER Answer = Message;
    ULONG Operation = Request->Operation, Offset = Request->Offset, Length = Request->Length;
    ULONG Error = FILE_ERROR_DENIED, Count = 0;

    if (Operation < FILE_OPERATION_LIMIT && QfpIsDatabase(Request->Path))
    {
        switch (Operation & 3)
        {
            case FILE_READ:
                Error = Client->DatabaseSize ? 0 : FILE_ERROR_MISSING;
                if (Offset < Client->DatabaseSize)
                    Count = min(min(Length, Client->DatabaseSize - Offset), QFP_FILE_SIZE - FIELD_OFFSET(QFP_FILE_ANSWER, Data));
                RtlMoveMemory(Answer->Data, Client->Database + Offset, Count);
                break;

            case FILE_WRITE:
                Error = FILE_ERROR_FULL;
                if (Offset > Client->DatabaseSize || Length > QFP_DATABASE_LIMIT - Offset)
                    break;
                RtlCopyMemory(Client->Database + Offset, Request->Data, Length);
                Client->DatabaseSize = Offset + Length;
                Client->DatabaseChanged = TRUE;
                Count = Length;
                Error = 0;
                break;

            case FILE_REMOVE:
                Error = Client->DatabaseSize ? 0 : FILE_ERROR_MISSING;
                Client->DatabaseSize = 0;
                Client->DatabaseChanged = TRUE;
                break;
        }
    }
    Answer->Error = Error;
    Answer->Count = Count;
}

static
VOID
QfpServeProtected(
    _In_ PQFP_CLIENT Client,
    _Inout_ PQFP_PROTECTED_MESSAGE Message)
{
    UCHAR Frames[QCOM_PROTECTED_WRITE_FRAMES * QFP_FRAME_SIZE];
    BOOLEAN Write = Message->Operation == PROTECTED_WRITE;
    ULONG FrameCount = Write ? Message->Count : 1;
    ULONG AnswerCount = Write ? 1 : Message->Count;
    NTSTATUS Status = STATUS_ACCESS_DENIED;

    if ((Write || Message->Operation == PROTECTED_READ) && FrameCount && FrameCount <= QCOM_PROTECTED_WRITE_FRAMES && AnswerCount &&
        AnswerCount <= (QFP_PROTECTED_SIZE - PROTECTED_DATA_OFFSET) / QFP_FRAME_SIZE &&
        (!Write || Message->PerTransfer == FrameCount) && Message->Offset >= sizeof(*Message) &&
        Message->Offset <= QFP_PROTECTED_SIZE - FrameCount * QFP_FRAME_SIZE)
    {
        RtlCopyMemory(Frames, (PUCHAR)Message + Message->Offset, FrameCount * QFP_FRAME_SIZE);
        if (QcomProtectedMayPass(Frames, FrameCount, Write && Client->AllowProtectedWrites) &&
            Write == (QcomProtectedField(Frames, 510) == QCOM_PROTECTED_TYPE_WRITE))
        {
            Status = Client->Protected(Client, Frames, FrameCount, (PUCHAR)Message + PROTECTED_DATA_OFFSET, AnswerCount);
        }
    }
    Message->Count = NT_SUCCESS(Status) ? 0 : (ULONG)-1;
    Message->Length = NT_SUCCESS(Status) ? AnswerCount * QFP_FRAME_SIZE : 0;
    Message->Offset = PROTECTED_DATA_OFFSET;
}

BOOLEAN
QfpServe(
    _In_ PQFP_CLIENT Client,
    _In_ ULONG64 Listener)
{
    PUCHAR Buffer;
    ULONG Size;

    switch (Listener)
    {
        case 10:
            Buffer = Client->Area + QFP_PLAIN_FILE_OFFSET;
            Size = QFP_PLAIN_FILE_SIZE;
            break;
        case 0x7000:
            Buffer = Client->Area + QFP_FILE_OFFSET;
            Size = QFP_FILE_SIZE;
            break;
        case 0x2000:
            Buffer = Client->Area + QFP_PROTECTED_OFFSET;
            Size = QFP_PROTECTED_SIZE;
            break;
        default:
            return FALSE;
    }
    Client->Sync(Client, Buffer, Size);
    if (Listener == 10)
        QfpServePlainFile(Client, (PULONG)Buffer);
    else if (Listener == 0x7000)
        QfpServeFile(Client, Buffer);
    else
        QfpServeProtected(Client, (PQFP_PROTECTED_MESSAGE)Buffer);
    Client->Sync(Client, Buffer, Size);
    return TRUE;
}
