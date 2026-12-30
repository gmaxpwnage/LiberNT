/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Orders to the fingerprint program
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomfp.h"

#define GROUP_FILE                  2
#define GROUP_AUTHORIZATION         3
#define GROUP_SENSOR                10
#define GROUP_FINGER                11

#define SENSOR_START                0

#define FINGER_BEGIN_ENROLL         0
#define FINGER_ENROLL_IMAGE         1
#define FINGER_END_ENROLL           2
#define FINGER_IDENTIFY             3
#define FINGER_UPDATE               4
#define FINGER_LOAD_EMPTY           6
#define FINGER_LIST                 7
#define FINGER_DELETE               8
#define FINGER_SET_GROUP            9

#define FILE_LOAD                   11
#define FILE_STORE                  12

#define AUTHORIZATION_CHALLENGE     2
#define AUTHORIZATION_ENROLL        3
#define AUTHORIZATION_KEY           5

#define ORDER_MESSAGE_SIZE          64
#define ORDER_DATA_SIZE             0x400
#define ORDER_FAILED                (-201)

typedef struct _QFP_ORDER
{
    ULONG Group;
    ULONG Command;
    LONG Result;
    ULONG Value;
    UCHAR Data[ORDER_DATA_SIZE];
} QFP_ORDER, *PQFP_ORDER;

C_ASSERT(sizeof(QFP_ORDER) <= QFP_SHARED_SIZE);

static
NTSTATUS
QfpOrder(
    _In_ PQFP_SENSOR Sensor,
    _In_ ULONG Group,
    _In_ ULONG Command,
    _In_ ULONG Value,
    _In_reads_bytes_opt_(Size) const VOID *Data,
    _In_ ULONG Size,
    _Out_ PLONG Result)
{
    PQFP_CLIENT Client = &Sensor->Client;
    PQFP_ORDER Order = (PQFP_ORDER)(Client->Area + QFP_SHARED_OFFSET);
    PULONG Message = (PULONG)(Client->Area + QFP_MESSAGE_OFFSET);
    NTSTATUS Status;

    *Result = ORDER_FAILED;
    if (Size > ORDER_DATA_SIZE)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(Order, QFP_SHARED_SIZE);
    Order->Group = Group;
    Order->Command = Command;
    Order->Value = Value;
    if (Size)
        RtlCopyMemory(Order->Data, Data, Size);
    RtlZeroMemory(Message, ORDER_MESSAGE_SIZE);
    Message[0] = QFP_SHARED_SIZE;
    Message[1] = (ULONG)(Client->AreaPhysical + QFP_SHARED_OFFSET);
    Status = QfpSend(Client, Sensor->Finger, ORDER_MESSAGE_SIZE, ORDER_MESSAGE_SIZE, QFP_SHARED_SIZE);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Message[ORDER_MESSAGE_SIZE / sizeof(ULONG)])
        return STATUS_IO_DEVICE_ERROR;
    *Result = Order->Result;
    return Order->Result < 0 ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}

static
PQFP_ORDER
QfpOrderAnswer(
    _In_ PQFP_SENSOR Sensor)
{
    return (PQFP_ORDER)(Sensor->Client.Area + QFP_SHARED_OFFSET);
}

NTSTATUS
QfpFingerStart(
    _In_ PQFP_SENSOR Sensor)
{
    LONG Result;
    NTSTATUS Status = QfpOrder(Sensor, GROUP_SENSOR, SENSOR_START, 0, NULL, 0, &Result);

    return NT_SUCCESS(Status) ? QfpFingerStep(Sensor, QfpSleep, &Result) : Status;
}

NTSTATUS
QfpFingerStep(
    _In_ PQFP_SENSOR Sensor,
    _In_ QFP_STEP Step,
    _Out_ PLONG Result)
{
    static const UCHAR Commands[] = { 2, 1, 3, 4, 5 };

    ASSERT((ULONG)Step < RTL_NUMBER_OF(Commands));
    return QfpOrder(Sensor, GROUP_SENSOR, Commands[Step], 0, NULL, 0, Result);
}

NTSTATUS
QfpFingerLoad(
    _In_ PQFP_SENSOR Sensor)
{
    LONG Result;
    NTSTATUS Status;

    if (Sensor->Client.DatabaseSize)
        Status = QfpOrder(Sensor, GROUP_FILE, FILE_LOAD, sizeof(QFP_DATABASE_PATH), QFP_DATABASE_PATH, sizeof(QFP_DATABASE_PATH), &Result);
    else
        Status = QfpOrder(Sensor, GROUP_FINGER, FINGER_LOAD_EMPTY, 0, NULL, 0, &Result);
    if (!NT_SUCCESS(Status))
        return Status;
    return QfpOrder(Sensor, GROUP_FINGER, FINGER_SET_GROUP, 0, NULL, 0, &Result);
}

NTSTATUS
QfpFingerStore(
    _In_ PQFP_SENSOR Sensor)
{
    LONG Result;

    return QfpOrder(Sensor, GROUP_FILE, FILE_STORE, sizeof(QFP_DATABASE_PATH), QFP_DATABASE_PATH, sizeof(QFP_DATABASE_PATH), &Result);
}

NTSTATUS
QfpFingerBeginEnroll(
    _In_ PQFP_SENSOR Sensor)
{
    LONG Result;

    return QfpOrder(Sensor, GROUP_FINGER, FINGER_BEGIN_ENROLL, 0, NULL, 0, &Result);
}

NTSTATUS
QfpFingerEnrollImage(
    _In_ PQFP_SENSOR Sensor,
    _Out_ PLONG Result,
    _Out_ PULONG Remaining)
{
    NTSTATUS Status = QfpOrder(Sensor, GROUP_FINGER, FINGER_ENROLL_IMAGE, 0, NULL, 0, Result);

    *Remaining = QfpOrderAnswer(Sensor)->Value;
    return Status;
}

NTSTATUS
QfpFingerEndEnroll(
    _In_ PQFP_SENSOR Sensor,
    _Out_ PULONG Template)
{
    LONG Result;
    NTSTATUS Status = QfpOrder(Sensor, GROUP_FINGER, FINGER_END_ENROLL, 0, NULL, 0, &Result);

    *Template = NT_SUCCESS(Status) ? QfpOrderAnswer(Sensor)->Value : 0;
    return Status;
}

NTSTATUS
QfpFingerIdentify(
    _In_ PQFP_SENSOR Sensor,
    _Out_ PLONG Result,
    _Out_ PULONG Template,
    _Out_ PBOOLEAN Changed)
{
    NTSTATUS Status = QfpOrder(Sensor, GROUP_FINGER, FINGER_IDENTIFY, 0, NULL, 0, Result);
    LONG Ignored;

    *Template = NT_SUCCESS(Status) && !*Result ? QfpOrderAnswer(Sensor)->Value : 0;
    *Changed = FALSE;
    /* The update also ends the identification: without it the program refuses the next touch */
    if (NT_SUCCESS(Status) && NT_SUCCESS(QfpOrder(Sensor, GROUP_FINGER, FINGER_UPDATE, 0, NULL, 0, &Ignored)))
        *Changed = QfpOrderAnswer(Sensor)->Value != 0;
    return Status;
}

NTSTATUS
QfpFingerList(
    _In_ PQFP_SENSOR Sensor,
    _Out_writes_(QFP_TEMPLATE_LIMIT) PULONG Templates,
    _Out_ PULONG Count)
{
    LONG Result;
    NTSTATUS Status = QfpOrder(Sensor, GROUP_FINGER, FINGER_LIST, QFP_TEMPLATE_LIMIT, NULL, 0, &Result);

    *Count = 0;
    if (!NT_SUCCESS(Status))
        return Status;
    if (QfpOrderAnswer(Sensor)->Value > QFP_TEMPLATE_LIMIT)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    *Count = QfpOrderAnswer(Sensor)->Value;
    RtlCopyMemory(Templates, QfpOrderAnswer(Sensor)->Data, *Count * sizeof(ULONG));
    return STATUS_SUCCESS;
}

NTSTATUS
QfpFingerDelete(
    _In_ PQFP_SENSOR Sensor,
    _In_ ULONG Template)
{
    LONG Result;

    return QfpOrder(Sensor, GROUP_FINGER, FINGER_DELETE, Template, NULL, 0, &Result);
}

NTSTATUS
QfpFingerChallenge(
    _In_ PQFP_SENSOR Sensor,
    _Out_ PULONG64 Challenge)
{
    LONG Result;
    NTSTATUS Status = QfpOrder(Sensor, GROUP_AUTHORIZATION, AUTHORIZATION_CHALLENGE, 0, NULL, 0, &Result);

    RtlCopyMemory(Challenge, QfpOrderAnswer(Sensor)->Data, sizeof(*Challenge));
    return NT_SUCCESS(Status) && !*Challenge ? STATUS_DEVICE_PROTOCOL_ERROR : Status;
}

NTSTATUS
QfpFingerAuthorize(
    _In_ PQFP_SENSOR Sensor,
    _In_reads_bytes_(Size) const VOID *Token,
    _In_ ULONG Size)
{
    LONG Result;

    return QfpOrder(Sensor, GROUP_AUTHORIZATION, AUTHORIZATION_ENROLL, Size, Token, Size, &Result);
}

NTSTATUS
QfpFingerSetKey(
    _In_ PQFP_SENSOR Sensor,
    _In_reads_bytes_(Size) const VOID *Key,
    _In_ ULONG Size)
{
    LONG Result;

    return QfpOrder(Sensor, GROUP_AUTHORIZATION, AUTHORIZATION_KEY, Size, Key, Size, &Result);
}
