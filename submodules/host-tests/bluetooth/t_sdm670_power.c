/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SDM670 shared register ownership and RPMh completion
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#define ASSERT assert
#define RTL_CONSTANT_STRING(x) x
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#define NT_SUCCESS(x) ((x) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_IO_TIMEOUT -1
#define STATUS_INSUFFICIENT_RESOURCES -2
#define STATUS_DEVICE_BUSY -3
#define PASSIVE_LEVEL 0
#define KeGetCurrentIrql() PASSIVE_LEVEL
#define TRUE 1
#define FALSE 0
#define VOID void
typedef const int *UNICODE_STRING;
typedef void *HANDLE, *PKEVENT;
typedef int NTSTATUS, BOOLEAN;
typedef uint32_t ULONG, *PULONG;
typedef unsigned char *PUCHAR;
static ULONG Registers[2048], Transactions, Writes;
static int Held, Opened, FailOpen, FailWait;

static PKEVENT
IoCreateSynchronizationEvent(UNICODE_STRING *Name, HANDLE *Handle)
{
    assert(*Name && !Opened);
    if (FailOpen)
        return NULL;
    Opened = 1;
    return *Handle = &Held;
}

static int
Acquire(PKEVENT Event)
{
    assert(Event == &Held && Opened && !Held);
    if (FailWait)
        return -1;
    Held = 1;
    return 0;
}
#define KeWaitForSingleObject(e, a, b, c, d) Acquire(e)
#define KeSetEvent(e, a, b) do { assert(Held && Opened); Held = 0; } while (0)
#define ZwClose(h) do { assert(!Held && Opened); Opened = 0; } while (0)
#define KeStallExecutionProcessor(x) assert(Held)
#define READ_REGISTER_ULONG(p) (assert(Held && Opened), *(p))

static void
WRITE_REGISTER_ULONG(PULONG Address, ULONG Data)
{
    assert(Held && Opened);
    ++Writes;
    *Address = Data;
    if (Address == Registers + 0xfb4 / 4 && Data == 0x1010000)
    {
        assert(Registers[0xfbc / 4] == 1);
        assert(Registers[0xfd0 / 4] == 0x10108);
        assert(Registers[0xfb0 / 4] == 1);
        ++Transactions;
    }
}

#include <sdm670power.h>

int main(void)
{
    ULONG Votes = 0x450263c0, Added = 0;
    NTSTATUS Status;

    FailOpen = 1;
    Status = Sdm670ClockVote(&Votes, 0x100c0, 0, &Added);
    assert(Status == STATUS_INSUFFICIENT_RESOURCES && !Writes);
    FailOpen = 0;
    FailWait = 1;
    Status = Sdm670ClockVote(&Votes, 0x100c0, 0, &Added);
    assert(Status == STATUS_DEVICE_BUSY && !Writes && !Opened);
    FailWait = 0;
    Status = Sdm670ClockVote(&Votes, 0x100c0, 0, &Added);
    assert(!Status && Votes == 0x450363c0 && Added == 0x10000);
    Status = Sdm670ClockVote(&Votes, 0x300000, 0, NULL);
    assert(!Status);
    Status = Sdm670ClockVote(&Votes, 0, Added, NULL);
    assert(!Status && Votes == 0x453263c0);
    Status = Sdm670RadioPower((PUCHAR)Registers, 1);
    assert(Status == STATUS_IO_TIMEOUT && Transactions == 1);
    assert(!Held && !Opened && !Registers[0xfb4 / 4] && !Registers[0xfbc / 4]);
    Registers[0xfdc / 4] = 0x10000;
    Status = Sdm670RadioPower((PUCHAR)Registers, 1);
    assert(!Status && Transactions == 14);
    assert(!Held && !Opened && Registers[0xfd4 / 4] == 0x4c404 && Registers[0xfd8 / 4] == 1);
    return 0;
}
