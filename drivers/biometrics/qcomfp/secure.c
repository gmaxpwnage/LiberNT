/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls into the secure world
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomfp.h"

#define SECURE_APP_START            0x32000101
#define SECURE_APP_SHUTDOWN         0x32000102
#define SECURE_APP_LOOKUP           0x32000103
#define SECURE_LISTENER_REGISTER    0x32000201
#define SECURE_LISTENER_REMOVE      0x32000202
#define SECURE_LISTENER_ANSWER      0x32000203
#define SECURE_APP_SEND             0x30000006

#define SECURE_VALUES(Count)        (Count)
#define SECURE_LOOKUP_ARGUMENTS     0x22
#define SECURE_REGISTER_ARGUMENTS   0x83
#define SECURE_SEND_ARGUMENTS       0x8887

#define SECURE_INCOMPLETE           1
#define SECURE_ARGUMENT_LIMIT       10
#define SECURE_TURN_LIMIT           4096

#define SECURE_LIST_OFFSET          0x100
#define SECURE_LIST_SIZE            32
#define SECURE_NAME_OFFSET          0x200
#define SECURE_NAME_SIZE            64
#define SECURE_SINGLE_BUFFER        0x80000000

static const struct
{
    ULONG Number;
    ULONG Offset;
    ULONG Size;
} QfpListeners[] =
{
    { 10, QFP_PLAIN_FILE_OFFSET, QFP_PLAIN_FILE_SIZE },
    { 0x7000, QFP_FILE_OFFSET, QFP_FILE_SIZE },
    { 0x2000, QFP_PROTECTED_OFFSET, QFP_PROTECTED_SIZE },
};

static
VOID
QfpCall(
    _In_ PQFP_CLIENT Client,
    _In_ ULONG Function,
    _In_ ULONG Description,
    _In_reads_(SECURE_ARGUMENT_LIMIT) const ULONG64 *Arguments,
    _Out_ PQFP_ANSWER Answer)
{
    ULONG64 Registers[4] = { Arguments[0], Arguments[1], Arguments[2], Arguments[3] };

    if ((Description & 0xF) > RTL_NUMBER_OF(Registers))
    {
        RtlCopyMemory(Client->Area + QFP_ARGUMENTS_OFFSET, &Arguments[3], (SECURE_ARGUMENT_LIMIT - 3) * sizeof(ULONG64));
        Client->Sync(Client, Client->Area + QFP_ARGUMENTS_OFFSET, (SECURE_ARGUMENT_LIMIT - 3) * sizeof(ULONG64));
        Registers[3] = Client->AreaPhysical + QFP_ARGUMENTS_OFFSET;
    }
    Client->Call(Client, Function, Description, Registers, Answer);
}

static
NTSTATUS
QfpCallAndServe(
    _In_ PQFP_CLIENT Client,
    _In_ ULONG Function,
    _In_ ULONG Description,
    _In_reads_(SECURE_ARGUMENT_LIMIT) const ULONG64 *Arguments,
    _Out_ PQFP_ANSWER Answer)
{
    ULONG64 Served[SECURE_ARGUMENT_LIMIT];
    ULONG Turn;

    QfpCall(Client, Function, Description, Arguments, Answer);
    for (Turn = 0; !Answer->Error && Answer->Result == SECURE_INCOMPLETE; ++Turn)
    {
        RtlZeroMemory(Served, sizeof(Served));
        Served[0] = Answer->Data;
        if (Turn >= SECURE_TURN_LIMIT || !QfpServe(Client, Answer->Data))
            Served[1] = 0xFFFFFFFF;
        QfpCall(Client, SECURE_LISTENER_ANSWER, SECURE_VALUES(2), Served, Answer);
    }
    return Answer->Error || Answer->Result ? STATUS_IO_DEVICE_ERROR : STATUS_SUCCESS;
}

NTSTATUS
QfpFindApplication(
    _In_ PQFP_CLIENT Client,
    _In_z_ PCSTR Name,
    _Out_ PULONG Application)
{
    ULONG64 Arguments[SECURE_ARGUMENT_LIMIT] = { Client->AreaPhysical + SECURE_NAME_OFFSET, strlen(Name) };
    QFP_ANSWER Answer;

    *Application = 0;
    if (Arguments[1] >= SECURE_NAME_SIZE)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(Client->Area + SECURE_NAME_OFFSET, SECURE_NAME_SIZE);
    RtlCopyMemory(Client->Area + SECURE_NAME_OFFSET, Name, (SIZE_T)Arguments[1]);
    Client->Sync(Client, Client->Area + SECURE_NAME_OFFSET, SECURE_NAME_SIZE);
    QfpCall(Client, SECURE_APP_LOOKUP, SECURE_LOOKUP_ARGUMENTS, Arguments, &Answer);
    if (Answer.Error)
        return STATUS_IO_DEVICE_ERROR;
    if (Answer.Result)
        return STATUS_NOT_FOUND;
    *Application = (ULONG)Answer.Data;
    return STATUS_SUCCESS;
}

NTSTATUS
QfpStartApplication(
    _In_ PQFP_CLIENT Client,
    _In_ ULONG64 Image,
    _In_ ULONG HeaderSize,
    _In_ ULONG Size,
    _Out_ PULONG Application)
{
    ULONG64 Arguments[SECURE_ARGUMENT_LIMIT] = { HeaderSize, Size, Image };
    QFP_ANSWER Answer;
    NTSTATUS Status;

    *Application = 0;
    Status = QfpCallAndServe(Client, SECURE_APP_START, SECURE_VALUES(3), Arguments, &Answer);
    /* Loading leaves cache lines of locked memory behind. Written back later, they stop the processor until the watchdog bites */
    Client->SyncAll(Client);
    if (NT_SUCCESS(Status))
        *Application = (ULONG)Answer.Data;
    return Status;
}

NTSTATUS
QfpStopApplication(
    _In_ PQFP_CLIENT Client,
    _In_ ULONG Application)
{
    ULONG64 Arguments[SECURE_ARGUMENT_LIMIT] = { Application };
    QFP_ANSWER Answer;

    return QfpCallAndServe(Client, SECURE_APP_SHUTDOWN, SECURE_VALUES(1), Arguments, &Answer);
}

NTSTATUS
QfpRegisterListeners(
    _In_ PQFP_CLIENT Client)
{
    ULONG64 Arguments[SECURE_ARGUMENT_LIMIT] = { 0 };
    QFP_ANSWER Answer;
    ULONG Index;

    RtlZeroMemory(Client->Area, QFP_AREA_SIZE);
    Client->Sync(Client, Client->Area, QFP_AREA_SIZE);
    for (Index = 0; Index < RTL_NUMBER_OF(QfpListeners); ++Index)
    {
        Arguments[0] = QfpListeners[Index].Number;
        Arguments[1] = Client->AreaPhysical + QfpListeners[Index].Offset;
        Arguments[2] = QfpListeners[Index].Size;
        QfpCall(Client, SECURE_LISTENER_REGISTER, SECURE_REGISTER_ARGUMENTS, Arguments, &Answer);
        if (Answer.Error || Answer.Result)
        {
            QfpRemoveListeners(Client);
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
    }
    return STATUS_SUCCESS;
}

VOID
QfpRemoveListeners(
    _In_ PQFP_CLIENT Client)
{
    ULONG64 Arguments[SECURE_ARGUMENT_LIMIT] = { 0 };
    QFP_ANSWER Answer;
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(QfpListeners); ++Index)
    {
        Arguments[0] = QfpListeners[Index].Number;
        QfpCall(Client, SECURE_LISTENER_REMOVE, SECURE_VALUES(1), Arguments, &Answer);
    }
}

NTSTATUS
QfpSend(
    _In_ PQFP_CLIENT Client,
    _In_ ULONG Application,
    _In_ ULONG RequestSize,
    _In_ ULONG AnswerSize,
    _In_ ULONG SharedSize)
{
    ULONG64 Message = Client->AreaPhysical + QFP_MESSAGE_OFFSET;
    ULONG64 Arguments[SECURE_ARGUMENT_LIMIT] =
    {
        Application, Message, RequestSize, Message + RequestSize, AnswerSize,
        Client->AreaPhysical + SECURE_LIST_OFFSET, SECURE_LIST_SIZE
    };
    PULONG List = (PULONG)(Client->Area + SECURE_LIST_OFFSET);
    QFP_ANSWER Answer;
    NTSTATUS Status;

    if (!RequestSize || !AnswerSize || RequestSize > QFP_MESSAGE_SIZE || AnswerSize > QFP_MESSAGE_SIZE - RequestSize ||
        SharedSize > QFP_SHARED_SIZE)
    {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(List, SECURE_LIST_SIZE);
    if (SharedSize)
    {
        List[0] = SECURE_SINGLE_BUFFER | sizeof(ULONG);
        List[1] = SharedSize;
        Client->Sync(Client, Client->Area + QFP_SHARED_OFFSET, SharedSize);
    }
    RtlZeroMemory(Client->Area + QFP_MESSAGE_OFFSET + RequestSize, AnswerSize);
    Client->Sync(Client, List, SECURE_LIST_SIZE);
    Client->Sync(Client, Client->Area + QFP_MESSAGE_OFFSET, RequestSize + AnswerSize);
    Status = QfpCallAndServe(Client, SECURE_APP_SEND, SECURE_SEND_ARGUMENTS, Arguments, &Answer);
    Client->Sync(Client, Client->Area + QFP_MESSAGE_OFFSET, RequestSize + AnswerSize);
    if (SharedSize)
        Client->Sync(Client, Client->Area + QFP_SHARED_OFFSET, SharedSize);
    return Status;
}
