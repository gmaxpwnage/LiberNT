/*
 * PROJECT:     LiberNT Qualcomm Venus Video Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver state
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <ntifs.h>
#include <ntstrsafe.h>
#include <libernt/drivers/fdtdrv.h>
#include <libernt/drivers/qcomvenus.h>
#define NDEBUG
#include <debug.h>

#define VENUS_TAG                   'sneV'

#define VenusRead(Base, Offset)         READ_REGISTER_ULONG((PULONG)((Base) + (Offset)))
#define VenusWrite(Base, Offset, Value) WRITE_REGISTER_ULONG((PULONG)((Base) + (Offset)), (Value))
/* The hardware tests print every packet here */
#define VenusTrace(Packet, Words)

#include "venus.h"

/* The addresses of the video hardware are 1 GB, which one table of the second level describes */
#define VENUS_SPACE_BASE            0x80000000UL
#define VENUS_SPACE_PAGES           0x40000
#define VENUS_SPACE_TABLES          512
#define VENUS_TABLE_ENTRIES         512
C_ASSERT(VENUS_SPACE_BASE >= VENUS_ADDRESS_LOW && VENUS_SPACE_BASE + 0x40000000UL <= VENUS_ADDRESS_HIGH);

#define VENUS_MAXIMUM_WIDTH         4096
#define VENUS_MAXIMUM_HEIGHT        2304

typedef struct _VENUS_DEVICE
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Pdo;
    PDEVICE_OBJECT Lower;
    BOOLEAN Started;

    VENUS_HARDWARE Hardware;
    FAST_MUTEX HardwareLock;
    ULONG64 FirmwareBase;
    ULONG64 FirmwareSize;

    /* Held while the hardware is started or stopped. Users are the open decoders. */
    KMUTEX PowerLock;
    ULONG Users;
    BOOLEAN Running;
    BOOLEAN Stopping;

    CM_PARTIAL_RESOURCE_DESCRIPTOR Line;
    PKINTERRUPT Interrupt;
    KDPC Dpc;
    KEVENT ReceiveEvent;
    KEVENT StartEvent;
    PKTHREAD Thread;

    FAST_MUTEX SpaceLock;
    FDT_DRIVER_BANK Bank;
    PULONG64 Root;
    PULONG64 Directory;
    PULONG64 Tables[VENUS_SPACE_TABLES];
    PULONG PageBits;
    RTL_BITMAP Pages;
} VENUS_DEVICE, *PVENUS_DEVICE;

typedef struct _VENUS_CLIENT
{
    VENUS_SESSION Session;
    KEVENT Event;
    KMUTEX Lock;
    BOOLEAN Counted;
} VENUS_CLIENT, *PVENUS_CLIENT;

/* firmware.c */
BOOLEAN
VenusHaveImage(VOID);

NTSTATUS
VenusLoadImage(
    _Inout_ PVENUS_DEVICE Device);

VOID
VenusUnloadImage(VOID);

/* memory.c */
NTSTATUS
VenusSpaceCreate(
    _Inout_ PVENUS_DEVICE Device);

VOID
VenusSpaceDestroy(
    _Inout_ PVENUS_DEVICE Device);
