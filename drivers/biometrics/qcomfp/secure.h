/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Secure world client and the services it needs, free of kernel objects
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define QFP_PAGE                    0x1000
#define QFP_MESSAGE_SIZE            0x2000
#define QFP_SHARED_SIZE             0x1000
#define QFP_PLAIN_FILE_SIZE         0x5000
#define QFP_FILE_SIZE               0x7E000
#define QFP_PROTECTED_SIZE          0x7000

#define QFP_ARGUMENTS_OFFSET        0
#define QFP_MESSAGE_OFFSET          QFP_PAGE
#define QFP_SHARED_OFFSET           (QFP_MESSAGE_OFFSET + QFP_MESSAGE_SIZE)
#define QFP_PLAIN_FILE_OFFSET       (QFP_SHARED_OFFSET + QFP_SHARED_SIZE)
#define QFP_PROTECTED_OFFSET        (QFP_PLAIN_FILE_OFFSET + QFP_PLAIN_FILE_SIZE)
#define QFP_FILE_OFFSET             (QFP_PROTECTED_OFFSET + QFP_PROTECTED_SIZE)
#define QFP_AREA_SIZE               (QFP_FILE_OFFSET + QFP_FILE_SIZE)

#define QFP_FRAME_SIZE              512
#define QFP_DATABASE_LIMIT          0x40000
#define QFP_DATABASE_PATH           "/data/vendor/libernt/finger.db"

typedef struct _QFP_ANSWER
{
    LONG64 Error;
    LONG64 Result;
    ULONG64 Type;
    ULONG64 Data;
} QFP_ANSWER, *PQFP_ANSWER;

typedef struct _QFP_CLIENT QFP_CLIENT, *PQFP_CLIENT;

typedef VOID (*PQFP_CALL)(_In_ PQFP_CLIENT Client, _In_ ULONG Function, _In_ ULONG Description,
                          _In_reads_(4) const ULONG64 *Registers, _Out_ PQFP_ANSWER Answer);
typedef VOID (*PQFP_SYNC)(_In_ PQFP_CLIENT Client, _In_ PVOID Address, _In_ ULONG Length);
typedef VOID (*PQFP_SYNC_ALL)(_In_ PQFP_CLIENT Client);
typedef NTSTATUS (*PQFP_PROTECTED)(_In_ PQFP_CLIENT Client, _In_reads_bytes_(FrameCount * QFP_FRAME_SIZE) PUCHAR Frames,
                                   _In_ ULONG FrameCount, _Out_writes_bytes_(AnswerCount * QFP_FRAME_SIZE) PUCHAR Answer,
                                   _In_ ULONG AnswerCount);

struct _QFP_CLIENT
{
    PUCHAR Area;
    ULONG64 AreaPhysical;
    PQFP_CALL Call;
    PQFP_SYNC Sync;
    PQFP_SYNC_ALL SyncAll;
    PQFP_PROTECTED Protected;
    PVOID Context;
    BOOLEAN AllowProtectedWrites;

    PUCHAR Database;
    ULONG DatabaseSize;
    BOOLEAN DatabaseChanged;
};

NTSTATUS QfpFindApplication(_In_ PQFP_CLIENT Client, _In_z_ PCSTR Name, _Out_ PULONG Application);
NTSTATUS QfpStartApplication(_In_ PQFP_CLIENT Client, _In_ ULONG64 Image, _In_ ULONG HeaderSize, _In_ ULONG Size, _Out_ PULONG Application);
NTSTATUS QfpStopApplication(_In_ PQFP_CLIENT Client, _In_ ULONG Application);
NTSTATUS QfpRegisterListeners(_In_ PQFP_CLIENT Client);
VOID QfpRemoveListeners(_In_ PQFP_CLIENT Client);
NTSTATUS QfpSend(_In_ PQFP_CLIENT Client, _In_ ULONG Application, _In_ ULONG RequestSize, _In_ ULONG AnswerSize, _In_ ULONG SharedSize);

BOOLEAN QfpServe(_In_ PQFP_CLIENT Client, _In_ ULONG64 Listener);
