/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Authorization of an enrollment by the key program
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomfp.h"

#define KEEPER_SET_VERSION          0x207
#define KEEPER_TOKEN_KEY            0x205
#define KEEPER_SHARING_VALUES       0x20E
#define KEEPER_AGREE                0x20F
#define KEEPER_ENROLL               0x1001
#define KEEPER_VERIFY               0x1002
#define KEEPER_DELETE_USER          0x1003

#define KEEPER_USER                 0x4C4E
#define KEEPER_FOR_FINGERPRINTS     2
#define KEEPER_ANSWER_SIZE          0x400
#define KEEPER_REQUEST_SIZE         0x80
#define KEEPER_SHARING_SIZE         64
#define KEEPER_HANDLE_SIZE          58
#define KEEPER_TOKEN_SIZE           69
#define KEEPER_KEY_LIMIT            0x380

static
NTSTATUS
QfpKeeperSend(
    _In_ PQFP_SENSOR Sensor,
    _In_reads_bytes_(Size) const VOID *Request,
    _In_ ULONG Size,
    _Out_writes_bytes_(KEEPER_ANSWER_SIZE) PULONG Answer)
{
    PUCHAR Message = Sensor->Client.Area + QFP_MESSAGE_OFFSET;
    NTSTATUS Status;

    RtlCopyMemory(Message, Request, Size);
    Status = QfpSend(&Sensor->Client, Sensor->Keeper, Size, KEEPER_ANSWER_SIZE, 0);
    RtlCopyMemory(Answer, Message + Size, KEEPER_ANSWER_SIZE);
    RtlSecureZeroMemory(Message, Size + KEEPER_ANSWER_SIZE);
    Sensor->Client.Sync(&Sensor->Client, Message, Size + KEEPER_ANSWER_SIZE);
    if (!NT_SUCCESS(Status))
        return Status;
    return Answer[0] ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}

/* Answers with data name its place, counted from the status, and its size */
static
const UCHAR *
QfpKeeperData(
    _In_reads_bytes_(KEEPER_ANSWER_SIZE) const ULONG *Answer,
    _In_ ULONG Limit,
    _Out_ PULONG Size)
{
    *Size = Answer[2];
    if (!Answer[2] || Answer[2] > Limit || Answer[1] < 3 * sizeof(ULONG) || Answer[1] > KEEPER_ANSWER_SIZE - Answer[2])
        return NULL;
    return (const UCHAR *)Answer + Answer[1];
}

NTSTATUS
QfpKeeperStart(
    _In_ PQFP_SENSOR Sensor)
{
    static const ULONG Version[] = { KEEPER_SET_VERSION, 4, 5, 4, 5, 0 };
    static const ULONG Values = KEEPER_SHARING_VALUES;
    static const ULONG TokenKey[] = { KEEPER_TOKEN_KEY, KEEPER_FOR_FINGERPRINTS };
    ULONG Agree[3 + KEEPER_SHARING_SIZE / sizeof(ULONG)] = { KEEPER_AGREE, 3 * sizeof(ULONG), 1 };
    ULONG Answer[KEEPER_ANSWER_SIZE / sizeof(ULONG)];
    const UCHAR *Key;
    ULONG Size;
    NTSTATUS Status;

    Status = QfpKeeperSend(Sensor, Version, sizeof(Version), Answer);
    if (NT_SUCCESS(Status))
        Status = QfpKeeperSend(Sensor, &Values, sizeof(Values), Answer);
    if (NT_SUCCESS(Status))
    {
        RtlCopyMemory(&Agree[3], &Answer[1], KEEPER_SHARING_SIZE);
        Status = QfpKeeperSend(Sensor, Agree, sizeof(Agree), Answer);
    }
    if (NT_SUCCESS(Status))
        Status = QfpKeeperSend(Sensor, TokenKey, sizeof(TokenKey), Answer);
    if (NT_SUCCESS(Status))
    {
        Key = QfpKeeperData(Answer, KEEPER_KEY_LIMIT, &Size);
        Status = Key ? QfpFingerSetKey(Sensor, Key, Size) : STATUS_DEVICE_PROTOCOL_ERROR;
    }
    RtlSecureZeroMemory(Answer, sizeof(Answer));
    return Status;
}

NTSTATUS
QfpKeeperAuthorizeEnroll(
    _In_ PQFP_SENSOR Sensor,
    _In_reads_(QFP_SECRET_SIZE) const UCHAR *Secret)
{
    static const ULONG Delete[] = { KEEPER_DELETE_USER, KEEPER_USER };
    ULONG Request[KEEPER_REQUEST_SIZE / sizeof(ULONG)];
    ULONG Answer[KEEPER_ANSWER_SIZE / sizeof(ULONG)];
    BOOLEAN Allowed = Sensor->Client.AllowProtectedWrites;
    const UCHAR *Data;
    ULONG64 Challenge;
    ULONG Size;
    NTSTATUS Status, DeleteStatus;

    C_ASSERT(8 * sizeof(ULONG) + KEEPER_HANDLE_SIZE + QFP_SECRET_SIZE <= KEEPER_REQUEST_SIZE);
    RtlZeroMemory(Request, sizeof(Request));
    Request[0] = KEEPER_ENROLL;
    Request[1] = KEEPER_USER;
    Request[6] = 8 * sizeof(ULONG);
    Request[7] = QFP_SECRET_SIZE;
    RtlCopyMemory(&Request[8], Secret, QFP_SECRET_SIZE);
    Sensor->Client.AllowProtectedWrites = TRUE;
    Status = QfpKeeperSend(Sensor, Request, 8 * sizeof(ULONG) + QFP_SECRET_SIZE, Answer);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Data = QfpKeeperData(Answer, KEEPER_HANDLE_SIZE, &Size);
    Status = Data && Size == KEEPER_HANDLE_SIZE ? QfpFingerChallenge(Sensor, &Challenge) : STATUS_DEVICE_PROTOCOL_ERROR;
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(Request, sizeof(Request));
        Request[0] = KEEPER_VERIFY;
        Request[1] = KEEPER_USER;
        RtlCopyMemory(&Request[2], &Challenge, sizeof(Challenge));
        Request[4] = 8 * sizeof(ULONG);
        Request[5] = KEEPER_HANDLE_SIZE;
        Request[6] = Request[4] + KEEPER_HANDLE_SIZE;
        Request[7] = QFP_SECRET_SIZE;
        RtlCopyMemory(&Request[8], Data, KEEPER_HANDLE_SIZE);
        RtlCopyMemory((PUCHAR)Request + Request[6], Secret, QFP_SECRET_SIZE);
        Status = QfpKeeperSend(Sensor, Request, 8 * sizeof(ULONG) + KEEPER_HANDLE_SIZE + QFP_SECRET_SIZE, Answer);
    }
    if (NT_SUCCESS(Status))
    {
        Data = QfpKeeperData(Answer, KEEPER_TOKEN_SIZE, &Size);
        Status = Data && Size == KEEPER_TOKEN_SIZE ? QfpFingerAuthorize(Sensor, Data, Size) : STATUS_DEVICE_PROTOCOL_ERROR;
    }
    DeleteStatus = QfpKeeperSend(Sensor, Delete, sizeof(Delete), Answer);
    if (NT_SUCCESS(Status))
        Status = DeleteStatus;

Exit:
    Sensor->Client.AllowProtectedWrites = Allowed;
    RtlSecureZeroMemory(Request, sizeof(Request));
    RtlSecureZeroMemory(Answer, sizeof(Answer));
    return Status;
}
