/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Qualcomm touch driver finds and reads a Synaptics S3706B through the GENI I2C FIFOs
 * COPYRIGHT:   Copyright 2026 LiberNT
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VOID void
#define _In_
#define _In_reads_bytes_(x)
#define _In_reads_bytes_opt_(x)
#define _Out_
#define _Out_writes_bytes_(x)
#define _Out_writes_bytes_all_(x)
#define _Inout_
#define _Inout_updates_bytes_(x)
#define CHECK(x) do { if (!(x)) { printf("line %d: %s failed\n", __LINE__, #x); exit(1); } } while (0)
#define ASSERT CHECK
#define STATUS_SUCCESS ((NTSTATUS)0)
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BB)
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5)
#define STATUS_IO_DEVICE_ERROR ((NTSTATUS)0xC0000185)
#define STATUS_DEVICE_CONFIGURATION_ERROR ((NTSTATUS)0xC0000182)
#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define FALSE 0
#define TRUE 1
#define MAXULONG 0xFFFFFFFFu
#define MAXSHORT 0x7FFF
#define C_ASSERT(e) _Static_assert(e, #e)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define RtlEqualMemory(a, b, n) (memcmp(a, b, n) == 0)
#define RtlCopyMemory memcpy
#define DPRINT1(...) ((void)0)
typedef unsigned char UCHAR, *PUCHAR, BOOLEAN;
typedef unsigned short USHORT;
typedef unsigned int ULONG, *PULONG;
typedef unsigned long long ULONG64;
typedef int LONG;
typedef int NTSTATUS;
typedef void *PVOID, *PDEVICE_OBJECT, *PKTHREAD;
typedef unsigned long KSPIN_LOCK;
typedef struct { int Unused; } KEVENT, LIST_ENTRY;

#include "report.h"
#include "qcomtouch_defines.h"
#include "qcomtouch_types.h"

static UCHAR Engine[QUP_ENGINE_SIZE];
static UCHAR Chip[256][256], Pointer;
static USHORT ChipLength[256];
static ULONG Pending, TxLength, RxLength, Watermark, TxCount, RxCount, Reading, Busy, Dead, KeptBus;
static UCHAR TxData[256];
static TOUCH_REPORT Reports[16];
static ULONG ReportCount;

static void SetChip(UCHAR Register, const void *Data, ULONG Length)
{
    memcpy(Chip[Register], Data, Length);
    ChipLength[Register] = Length;
}

static UCHAR ChipByte(ULONG Index)
{
    ULONG Register = Pointer;

    /* A block register returns its own bytes, then the read carries on in the next register */
    while (Index >= (ChipLength[Register] ? ChipLength[Register] : 1))
    {
        Index -= ChipLength[Register] ? ChipLength[Register] : 1;
        Register = (Register + 1) & 0xFF;
    }
    return Chip[Register][Index];
}

static ULONG READ_REGISTER_ULONG(PULONG Address)
{
    ULONG Offset = (ULONG)((PUCHAR)Address - Engine), Value = 0, Index;

    if (Offset == GENI_M_IRQ_STATUS)
        return Pending | (Watermark && Busy && !Reading ? GENI_M_TX_WATERMARK : 0);
    if (Offset == GENI_RX_FIFO_STATUS)
        return Busy && Reading ? min((RxLength - RxCount + 3) / 4, 16u) : 0;
    if (Offset == GENI_RX_FIFO)
    {
        CHECK(Busy && Reading && RxCount < RxLength);
        for (Index = 0; Index < 4 && RxCount < RxLength; ++Index)
            Value |= (ULONG)ChipByte(RxCount++) << (8 * Index);
        if (RxCount == RxLength)
        {
            Busy = 0;
            Pending |= GENI_M_DONE;
        }
        return Value;
    }
    return *Address;
}

static void WRITE_REGISTER_ULONG(PULONG Address, ULONG Value)
{
    ULONG Offset = (ULONG)((PUCHAR)Address - Engine), Index;

    *Address = Value;
    if (Offset == GENI_M_IRQ_CLEAR)
        Pending &= ~Value;
    else if (Offset == GENI_I2C_TX_LENGTH)
        TxLength = Value;
    else if (Offset == GENI_I2C_RX_LENGTH)
        RxLength = Value;
    else if (Offset == GENI_TX_WATERMARK)
        Watermark = Value;
    else if (Offset == GENI_M_CMD_CTRL)
    {
        Busy = 0;
        Pending |= GENI_M_ABORTED;
    }
    else if (Offset == GENI_M_CMD0)
    {
        CHECK(!Busy);
        CHECK(((Value >> 9) & 0x7F) == 0x20);
        Reading = (Value >> 27) == 2;
        CHECK(!Reading || KeptBus);
        KeptBus = !Reading && (Value & GENI_I2C_KEEP_BUS);
        TxCount = RxCount = 0;
        Busy = !Dead;
        if (Dead == 1)
            Pending |= 1u << 10;
    }
    else if (Offset == GENI_TX_FIFO)
    {
        CHECK(Busy && !Reading && TxCount < TxLength);
        for (Index = 0; Index < 4 && TxCount < TxLength; ++Index)
            TxData[TxCount++] = (UCHAR)(Value >> (8 * Index));
        if (TxCount == TxLength)
        {
            Pointer = TxData[0];
            for (Index = 1; Index < TxLength; ++Index)
                Chip[Pointer][Index - 1] = TxData[Index];
            Busy = 0;
            Pending |= GENI_M_DONE;
        }
    }
}

static void KeStallExecutionProcessor(ULONG Microseconds) { (void)Microseconds; }

/* No time passes, so a finger that rests is not reported again */
static ULONG64 KeQueryInterruptTime(void) { return 1; }

static VOID TouchQueueReport(PTOUCH_DEVICE Device, const TOUCH_REPORT *Report)
{
    (void)Device;
    CHECK(ReportCount < 16);
    Reports[ReportCount++] = *Report;
}

#include "qcomtouch_code.h"

/* Register contents as read from a Pixel 3a */
static void LoadPixel3a(void)
{
    static const UCHAR F12[] = { 0x4B, 0x00, 0x13, 0x08, 0x01, 0x12 }, F01[] = { 0x2C, 0x23, 0x0D, 0x06, 0x01, 0x01 };
    static const UCHAR F34[] = { 0x24, 0x00, 0x0C, 0x00, 0x41, 0x34 };
    static const UCHAR ControlPresence[] = { 0x25, 0x00, 0x9F, 0xD4, 0x18, 0x06, 0x00, 0x00, 0x01, 0x20, 0x00 };
    static const UCHAR ControlStructure[] =
    {
        0x0F, 0x1F, 0x14, 0x87, 0x12, 0x14, 0x3F, 0x14, 0xC9, 0x01, 0x05, 0x80, 0x20, 0x07, 0x83, 0x02, 0x0B, 0x81, 0x04,
        0x03, 0x03, 0x04, 0x05, 0x03, 0x07, 0x02, 0x21, 0x01, 0x01, 0x1E, 0x1F, 0x10, 0x01, 0x04, 0x01, 0x08, 0x01
    };
    static const UCHAR DataPresence[] = { 0x09, 0x16, 0x80, 0x00, 0x00 };
    static const UCHAR DataStructure[] = { 0x50, 0xFF, 0x07, 0x01, 0x01, 0x05, 0x03, 0x02, 0x01 };
    static const UCHAR Limits[] = { 0x37, 0x04, 0xAB, 0x08, 0x2F, 0x44, 0x73, 0x42, 1, 1, 1, 1, 0x1E, 0x0F, 0x00 };
    ULONG Index;

    memset(Chip, 0, sizeof(Chip));
    memset(ChipLength, 0, sizeof(ChipLength));
    for (Index = 0; Index < 6; ++Index)
    {
        Chip[0xDD + Index][0] = F12[Index];
        Chip[0xE3 + Index][0] = F01[Index];
        Chip[0xE9 + Index][0] = F34[Index];
    }
    Chip[0x06][0] = 0x81;
    Chip[0x0E][0] = 0x07;
    Chip[0x4B][0] = 0x01;
    Chip[0x4F][0] = sizeof(ControlPresence);
    SetChip(0x50, ControlPresence, sizeof(ControlPresence));
    SetChip(0x51, ControlStructure, sizeof(ControlStructure));
    Chip[0x52][0] = sizeof(DataPresence);
    SetChip(0x53, DataPresence, sizeof(DataPresence));
    SetChip(0x54, DataStructure, sizeof(DataStructure));
    SetChip(0x13, Limits, sizeof(Limits));
    ChipLength[0x08] = 80;
}

static void SetFinger(ULONG Finger, UCHAR Type, USHORT X, USHORT Y)
{
    PUCHAR Object = &Chip[0x08][Finger * 8];

    Object[0] = Type;
    Object[1] = (UCHAR)X;
    Object[2] = (UCHAR)(X >> 8);
    Object[3] = (UCHAR)Y;
    Object[4] = (UCHAR)(Y >> 8);
    Chip[0x07][0] = 0x04;
}

/* The finger in one place of a report */
static void CheckContact(ULONG Report, ULONG Count, ULONG Place, UCHAR Id, UCHAR Tip, USHORT X, USHORT Y)
{
    const TOUCH_REPORT_CONTACT *Contact = &Reports[Report].Contacts[Place];

    CHECK(Reports[Report].Count == Count && Place < Count);
    CHECK(Contact->Id == Id && Contact->Tip == Tip && Contact->X == X && Contact->Y == Y);
}

int main(void)
{
    TOUCH_DEVICE Device;
    ULONG Before;

    memset(&Device, 0, sizeof(Device));
    Device.Engine = Engine;
    Device.Address = 0x20;
    LoadPixel3a();
    CHECK(!NT_SUCCESS(GeniInitialize(&Device)));
    *(PULONG)(Engine + GENI_FW_REVISION) = 0x0300;
    CHECK(NT_SUCCESS(GeniInitialize(&Device)));
    CHECK(NT_SUCCESS(RmiInitialize(&Device)));
    CHECK(Device.MaxX == 1079 && Device.MaxY == 2219);
    CHECK(Device.ObjectRegister == 0x08 && Device.ObjectCount == 10);
    CHECK(Device.InterruptBytes == 1 && Device.F12InterruptMask == 0x04);
    CHECK(Chip[0x0D][0] == 0x84 && Chip[0x0E][0] == 0x04);

    Chip[0x06][0] = 0;
    CHECK(NT_SUCCESS(TouchPoll(&Device)) && ReportCount == 0);
    SetFinger(1, 1, 540, 1110);
    CHECK(NT_SUCCESS(TouchPoll(&Device)) && ReportCount == 1);
    CheckContact(0, 1, 0, 1, 1, 540, 1110);
    CHECK(NT_SUCCESS(TouchPoll(&Device)) && ReportCount == 1);
    SetFinger(0, 1, 5, 5);
    CHECK(NT_SUCCESS(TouchPoll(&Device)) && ReportCount == 2);
    CheckContact(1, 2, 0, 0, 1, 5, 5);
    CheckContact(1, 2, 1, 1, 1, 540, 1110);
    SetFinger(1, 1, 5000, 1111);
    CHECK(NT_SUCCESS(TouchPoll(&Device)) && ReportCount == 3);
    CheckContact(2, 2, 1, 1, 1, 1079, 1111);
    SetFinger(1, 0, 0, 0);
    CHECK(NT_SUCCESS(TouchPoll(&Device)) && ReportCount == 4);
    CheckContact(3, 2, 1, 1, 0, 1079, 1111);
    SetFinger(0, 0, 0, 0);
    CHECK(NT_SUCCESS(TouchPoll(&Device)) && ReportCount == 5);
    CheckContact(4, 1, 0, 0, 0, 5, 5);
    CHECK(NT_SUCCESS(TouchPoll(&Device)) && ReportCount == 5);

    /* The display goes off with a finger on it: the finger is lifted, the sensor sleeps, and waking restores the settings */
    SetFinger(1, 1, 540, 1110);
    CHECK(NT_SUCCESS(TouchPoll(&Device)));
    Before = ReportCount;
    TouchSleepController(&Device);
    CHECK(ReportCount == Before + 1 && !Device.Contacts.Held && Reports[Before].Count == 1 && !Reports[Before].Contacts[0].Tip);
    CHECK(Chip[0x0D][0] == 0x81 && Chip[0x0E][0] == 0x04);
    CHECK(NT_SUCCESS(RmiConfigure(&Device)) && Chip[0x0D][0] == 0x84);
    SetFinger(1, 0, 0, 0);
    CHECK(NT_SUCCESS(TouchPoll(&Device)) && ReportCount == Before + 1);

    Chip[0x06][0] = 0x81;
    Chip[0x0D][0] = Chip[0x0E][0] = 0;
    CHECK(NT_SUCCESS(TouchPoll(&Device)) && Chip[0x0D][0] == 0x84 && Chip[0x0E][0] == 0x04);

    Dead = 1;
    CHECK(TouchPoll(&Device) == STATUS_IO_DEVICE_ERROR);
    Dead = 2;
    CHECK(TouchPoll(&Device) == STATUS_IO_TIMEOUT);
    Dead = 0;
    Chip[0x06][0] = 0;
    CHECK(NT_SUCCESS(TouchPoll(&Device)));

    Chip[0x54][2] = 0xFF;
    memset(&Chip[0x54][2], 0xFF, 7);
    CHECK(!NT_SUCCESS(RmiInitialize(&Device)));
    puts("ok");
    return 0;
}
