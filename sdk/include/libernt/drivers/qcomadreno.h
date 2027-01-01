/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Render node interface of the Adreno driver
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define QCOM_ADRENO_DEVICE_NAME     L"\\Device\\QcomAdreno"
#define QCOM_ADRENO_DOS_DEVICE_NAME L"\\DosDevices\\QcomAdreno"

/* Waiting blocks the caller, so a client that waits and submits from different threads opens the
 * device for overlapped I/O */
#define IOCTL_QCOM_ADRENO_QUERY     CTL_CODE(FILE_DEVICE_VIDEO, 0x940, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_QCOM_ADRENO_BO_CREATE CTL_CODE(FILE_DEVICE_VIDEO, 0x941, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_QCOM_ADRENO_BO_CLOSE  CTL_CODE(FILE_DEVICE_VIDEO, 0x942, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_QCOM_ADRENO_SUBMIT    CTL_CODE(FILE_DEVICE_VIDEO, 0x943, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_QCOM_ADRENO_WAIT      CTL_CODE(FILE_DEVICE_VIDEO, 0x944, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* Makes a buffer of the caller's own cached memory at CpuAddress, which stays pinned until the buffer is closed.
 * The GPU accesses images in blocks, which can reach past the end of the memory: it may do so for Padding bytes */
#define IOCTL_QCOM_ADRENO_BO_IMPORT CTL_CODE(FILE_DEVICE_VIDEO, 0x945, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* Waits until the work that other clients submitted before on an imported buffer is done, so that the processor can use
 * the memory. Without time it only asks */
#define IOCTL_QCOM_ADRENO_BO_WAIT   CTL_CODE(FILE_DEVICE_VIDEO, 0x946, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define QCOM_ADRENO_MAX_COMMANDS    512
#define QCOM_ADRENO_MAX_SHARED      32

/* The processor maps the buffer cached, and the GPU's accesses go through that cache */
#define QCOM_ADRENO_BO_COHERENT     0x00000001

typedef enum _QCOM_ADRENO_STATE
{
    QcomAdrenoStopped,
    QcomAdrenoPowered,
    QcomAdrenoManaged,
    QcomAdrenoVerified,
    QcomAdrenoReady,
    QcomAdrenoFailed
} QCOM_ADRENO_STATE;

typedef struct _QCOM_ADRENO_QUERY
{
    ULONG State;
    ULONG StartStatus;
    ULONG ChipId;
    /* The highest one */
    ULONG Frequency;
    ULONG GmemBase;
    ULONG GmemSize;
    /* The client's own newest fence and the last one that was reached */
    ULONG Submitted;
    ULONG Completed;
    ULONG Interrupts;
    ULONG Faults;
    ULONG64 Timestamp;
    ULONG64 FaultAddress;
    ULONG64 HangCommands;
    ULONG FaultStatus;
    ULONG HangInterrupts;
    ULONG HangFence;
    ULONG HangCommandsLeft;
    ULONG HangProtection;
    ULONG Restarts;
    /* Restarts that cost this client its unfinished work */
    ULONG ClientRestarts;
    /* 0 while the graphics block is switched off */
    ULONG CurrentFrequency;
    ULONG Sleeps;
} QCOM_ADRENO_QUERY, *PQCOM_ADRENO_QUERY;

typedef struct _QCOM_ADRENO_BO
{
    ULONG64 Size;
    ULONG64 GpuAddress;
    ULONG64 CpuAddress;
    ULONG Handle;
    ULONG Flags;
    ULONG Padding;
    ULONG Reserved;
} QCOM_ADRENO_BO, *PQCOM_ADRENO_BO;

typedef struct _QCOM_ADRENO_COMMAND
{
    ULONG64 GpuAddress;
    ULONG Dwords;
    ULONG Reserved;
} QCOM_ADRENO_COMMAND, *PQCOM_ADRENO_COMMAND;

/* The commands of one client run in their order, and fences count its submissions. Other clients' commands may run
 * before or after them, except for those that use the same shared memory: they keep the order of submission.
 * Shared holds the imported buffers that the commands use. If there are more than fit, SharedCount tells it, and the
 * commands keep their order with everybody's on any shared memory */
typedef struct _QCOM_ADRENO_SUBMIT
{
    ULONG Count;
    ULONG Fence;
    ULONG SharedCount;
    ULONG Shared[QCOM_ADRENO_MAX_SHARED];
    ULONG Reserved;
    QCOM_ADRENO_COMMAND Command[ANYSIZE_ARRAY];
} QCOM_ADRENO_SUBMIT, *PQCOM_ADRENO_SUBMIT;

typedef struct _QCOM_ADRENO_WAIT
{
    ULONG Fence;
    ULONG Milliseconds;
} QCOM_ADRENO_WAIT, *PQCOM_ADRENO_WAIT;

typedef struct _QCOM_ADRENO_BO_WAIT
{
    ULONG Handle;
    ULONG Milliseconds;
} QCOM_ADRENO_BO_WAIT, *PQCOM_ADRENO_BO_WAIT;
