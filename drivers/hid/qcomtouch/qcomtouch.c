/*
 * PROJECT:     LiberNT Qualcomm I2C Touch Screen Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Synaptics RMI4 touch screens behind an SDM670 GENI I2C controller, as a HID touch screen
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <ntddk.h>
#include <libernt/drivers/sdm670power.h>
#include <hidport.h>
#include <libernt/drivers/fdtdrv.h>
#include "report.h"

#define NDEBUG
#include <debug.h>

/* Votes that keep the second QUP block of the SDM670 clocked; bit 22 + n is serial engine n */
#define GCC_APCS_CLOCK_VOTE         0x5200C
#define GCC_QUP1_AHB_VOTES          0x00300000UL
#define GCC_QUP1_ENGINE_VOTE(n)     (1UL << (22 + (n)))
#define QUP1_WRAPPER_BASE           0xAC0000ULL
#define QUP1_ENGINE_BASE            0xA80000ULL
#define QUP_ENGINE_SIZE             0x4000
#define QUP1_ENGINES                8

#define GENI_FORCE_DEFAULT          0x020
#define GENI_OUTPUT_CTRL            0x024
#define GENI_CGC_CTRL               0x028
#define GENI_SER_M_CLK_CFG          0x048
#define GENI_FW_REVISION            0x068
#define GENI_FW_PROTOCOL_I2C        3
#define GENI_CLK_SEL                0x07C
#define GENI_BYTE_GRAN              0x254
#define GENI_DMA_MODE_EN            0x258
#define GENI_TX_PACKING_CFG0        0x260
#define GENI_TX_PACKING_CFG1        0x264
#define GENI_I2C_TX_LENGTH          0x26C
#define GENI_I2C_RX_LENGTH          0x270
#define GENI_I2C_SCL_COUNTERS       0x278
#define GENI_RX_PACKING_CFG0        0x284
#define GENI_RX_PACKING_CFG1        0x288
#define GENI_M_CMD0                 0x600
#define GENI_M_CMD_CTRL             0x604
#define GENI_M_CMD_ABORT            (1UL << 1)
#define GENI_M_IRQ_STATUS           0x610
#define GENI_M_IRQ_EN               0x614
#define GENI_M_IRQ_CLEAR            0x618
#define GENI_TX_FIFO                0x700
#define GENI_RX_FIFO                0x780
#define GENI_RX_FIFO_STATUS         0x804
#define GENI_RX_FIFO_WORDS          0x01FFFFFFUL
#define GENI_TX_WATERMARK           0x80C
#define GENI_RX_WATERMARK           0x810
#define GENI_GSI_EVENT_EN           0xE18
#define GENI_IRQ_EN                 0xE1C

#define GENI_M_DONE                 (1UL << 0)
#define GENI_M_ABORTED              (1UL << 5)
#define GENI_M_RX_LAST              (1UL << 27)
#define GENI_M_RX_WATERMARK         (1UL << 26)
#define GENI_M_TX_WATERMARK         (1UL << 30)
/* Overrun, illegal command, command failure, address NACK, bus protocol error, arbitration lost */
#define GENI_M_ERRORS               0x0000340EUL

#define GENI_I2C_WRITE              (1UL << 27)
#define GENI_I2C_READ               (2UL << 27)
#define GENI_I2C_KEEP_BUS           (1UL << 2)
#define GENI_I2C_ADDRESS(a)         ((ULONG)(a) << 9)

/* 400 kHz from the 19.2 MHz reference: divide by 2, 5 high, 12 low, 24 per cycle */
#define GENI_I2C_CLOCK_400K         ((2UL << 4) | 1)
#define GENI_I2C_COUNTERS_400K      ((5UL << 20) | (12UL << 10) | 24)
/* Four bytes in each FIFO word, first byte lowest */
#define GENI_PACKING_4X8_LOW        0x0007F8FEUL
#define GENI_PACKING_4X8_HIGH       0x000FFEFEUL

#define RMI_PAGE_SELECT             0xFF
#define RMI_PDT_FIRST               0xE9
#define RMI_PDT_ENTRY               6
#define RMI_PDT_LAST                0x05
#define RMI_F01_STATUS_UNCONFIGURED 0x80
#define RMI_F01_CTRL_SLEEP_MASK     0x03
#define RMI_F01_CTRL_SENSOR_SLEEP   0x01
#define RMI_F01_CTRL_NO_SLEEP       0x04
#define RMI_F01_CTRL_CONFIGURED     0x80
#define RMI_F12_HAS_DESCRIPTORS     0x01
#define RMI_MAX_BLOCK               255

#define TOUCH_POLL_MS               10
#define TOUCH_QUEUED_REPORTS        32

typedef struct _RMI_REGISTER_MAP
{
    UCHAR Presence[RMI_MAX_BLOCK];
    UCHAR Structure[RMI_MAX_BLOCK];
    ULONG PresenceStart;
    ULONG PresenceLength;
    ULONG StructureLength;
} RMI_REGISTER_MAP, *PRMI_REGISTER_MAP;

typedef struct _TOUCH_DEVICE
{
    PDEVICE_OBJECT LowerDevice;
    PDEVICE_OBJECT Pdo;

    PUCHAR Engine;
    ULONG EngineSize;
    UCHAR Address;

    UCHAR F01Data;
    UCHAR F01Control;
    UCHAR F12Query;
    UCHAR F12Data;
    UCHAR F12Control;
    ULONG InterruptBytes;
    ULONG F12InterruptByte;
    UCHAR F12InterruptMask;
    UCHAR ObjectRegister;
    ULONG ObjectCount;
    USHORT MaxX;
    USHORT MaxY;
    RMI_REGISTER_MAP Map;

    TOUCH_CONTACTS Contacts;
    ULONG Errors;

    PKTHREAD Thread;
    KEVENT StopEvent;
    /* The controller sleeps while the display is off, so that a touch in a pocket wakes nothing */
    PVOID DisplayWatch;
    KEVENT DisplayEvent;
    volatile LONG DisplayOff;
    BOOLEAN Started;

    KSPIN_LOCK QueueLock;
    LIST_ENTRY PendingReads;
    TOUCH_REPORT Queue[TOUCH_QUEUED_REPORTS];
    ULONG QueueHead;
    ULONG QueueCount;
} TOUCH_DEVICE, *PTOUCH_DEVICE;

static const GUID TouchGuidConsoleDisplayState =
    { 0x6FE69556, 0x704A, 0x47A0, { 0x8F, 0x24, 0xC2, 0x8D, 0x93, 0x6F, 0xDA, 0x47 } };

DRIVER_INITIALIZE DriverEntry;

static
PTOUCH_DEVICE
TouchGetDevice(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    return ((PHID_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->MiniDeviceExtension;
}

static
VOID
TouchSleep(
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -(LONGLONG)Milliseconds * 10000;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static
ULONG
GeniRead(
    _In_ PTOUCH_DEVICE Device,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Device->Engine + Offset));
}

static
VOID
GeniWrite(
    _In_ PTOUCH_DEVICE Device,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Device->Engine + Offset), Value);
}

static
NTSTATUS
GeniInitialize(
    _In_ PTOUCH_DEVICE Device)
{
    ULONG Revision = GeniRead(Device, GENI_FW_REVISION);

    if (((Revision >> 8) & 0xFF) != GENI_FW_PROTOCOL_I2C)
    {
        DPRINT1("qcomtouch: serial engine is not set up for I2C: %lx\n", Revision);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    GeniWrite(Device, GENI_GSI_EVENT_EN, 0);
    GeniWrite(Device, GENI_IRQ_EN, 0);
    GeniWrite(Device, GENI_M_IRQ_CLEAR, MAXULONG);
    GeniWrite(Device, GENI_CGC_CTRL, GeniRead(Device, GENI_CGC_CTRL) | 0x7F);
    GeniWrite(Device, GENI_OUTPUT_CTRL, 0x7F);
    GeniWrite(Device, GENI_FORCE_DEFAULT, 1);
    GeniWrite(Device, GENI_DMA_MODE_EN, GeniRead(Device, GENI_DMA_MODE_EN) & ~1UL);
    GeniWrite(Device, GENI_TX_PACKING_CFG0, GENI_PACKING_4X8_LOW);
    GeniWrite(Device, GENI_TX_PACKING_CFG1, GENI_PACKING_4X8_HIGH);
    GeniWrite(Device, GENI_RX_PACKING_CFG0, GENI_PACKING_4X8_LOW);
    GeniWrite(Device, GENI_RX_PACKING_CFG1, GENI_PACKING_4X8_HIGH);
    GeniWrite(Device, GENI_BYTE_GRAN, 0);
    GeniWrite(Device, GENI_RX_WATERMARK, 1);
    GeniWrite(Device, GENI_TX_WATERMARK, 0);
    GeniWrite(Device, GENI_M_IRQ_EN, GENI_M_DONE | GENI_M_ABORTED | GENI_M_RX_LAST | GENI_M_RX_WATERMARK |
                                     GENI_M_TX_WATERMARK | GENI_M_ERRORS);
    GeniWrite(Device, GENI_CLK_SEL, 0);
    GeniWrite(Device, GENI_SER_M_CLK_CFG, GENI_I2C_CLOCK_400K);
    GeniWrite(Device, GENI_I2C_SCL_COUNTERS, GENI_I2C_COUNTERS_400K);
    return STATUS_SUCCESS;
}

static
VOID
GeniAbort(
    _In_ PTOUCH_DEVICE Device)
{
    ULONG Retry;

    GeniWrite(Device, GENI_TX_WATERMARK, 0);
    GeniWrite(Device, GENI_M_CMD_CTRL, GENI_M_CMD_ABORT);
    for (Retry = 0; Retry < 1000 && !(GeniRead(Device, GENI_M_IRQ_STATUS) & GENI_M_ABORTED); ++Retry)
        KeStallExecutionProcessor(10);
    GeniWrite(Device, GENI_M_IRQ_CLEAR, MAXULONG);
}

static
NTSTATUS
GeniTransfer(
    _In_ PTOUCH_DEVICE Device,
    _In_ BOOLEAN Read,
    _In_ BOOLEAN KeepBus,
    _Inout_updates_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length)
{
    ULONG Status, Words, Word, Index, Done = 0, Retry;

    ASSERT(Length != 0);
    GeniWrite(Device, GENI_M_IRQ_CLEAR, MAXULONG);
    GeniWrite(Device, Read ? GENI_I2C_RX_LENGTH : GENI_I2C_TX_LENGTH, Length);
    GeniWrite(Device, GENI_M_CMD0, (Read ? GENI_I2C_READ : GENI_I2C_WRITE) | GENI_I2C_ADDRESS(Device->Address) |
                                   (KeepBus ? GENI_I2C_KEEP_BUS : 0));
    if (!Read)
        GeniWrite(Device, GENI_TX_WATERMARK, 1);

    /* 256 bytes take about 6 ms at 400 kHz */
    for (Retry = 0; Retry < 5000; ++Retry)
    {
        Status = GeniRead(Device, GENI_M_IRQ_STATUS);
        if (Status & GENI_M_ERRORS)
            break;
        if (Read)
        {
            Words = GeniRead(Device, GENI_RX_FIFO_STATUS) & GENI_RX_FIFO_WORDS;
            while (Words-- && Done < Length)
            {
                Word = GeniRead(Device, GENI_RX_FIFO);
                for (Index = 0; Index < sizeof(Word) && Done < Length; ++Index)
                    Buffer[Done++] = (UCHAR)(Word >> (8 * Index));
            }
        }
        else if (Done < Length && (Status & GENI_M_TX_WATERMARK))
        {
            for (Index = 0, Word = 0; Index < sizeof(Word) && Done < Length; ++Index)
                Word |= (ULONG)Buffer[Done++] << (8 * Index);
            GeniWrite(Device, GENI_TX_FIFO, Word);
            if (Done == Length)
                GeniWrite(Device, GENI_TX_WATERMARK, 0);
        }
        GeniWrite(Device, GENI_M_IRQ_CLEAR, Status);
        if (Status & GENI_M_DONE)
            return Done == Length ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
        KeStallExecutionProcessor(5);
    }
    GeniAbort(Device);
    return Retry == 5000 ? STATUS_IO_TIMEOUT : STATUS_IO_DEVICE_ERROR;
}

static
NTSTATUS
RmiRead(
    _In_ PTOUCH_DEVICE Device,
    _In_ UCHAR Register,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length)
{
    NTSTATUS Status = GeniTransfer(Device, FALSE, TRUE, &Register, sizeof(Register));

    if (NT_SUCCESS(Status))
        Status = GeniTransfer(Device, TRUE, FALSE, Buffer, Length);
    return Status;
}

static
NTSTATUS
RmiWrite(
    _In_ PTOUCH_DEVICE Device,
    _In_ UCHAR Register,
    _In_ UCHAR Value)
{
    UCHAR Buffer[2] = { Register, Value };

    return GeniTransfer(Device, FALSE, FALSE, Buffer, sizeof(Buffer));
}

/* A register map is three registers: the length of the presence block, that block, and the sizes of what is present */
static
NTSTATUS
RmiReadMap(
    _Inout_ PTOUCH_DEVICE Device,
    _In_ UCHAR Register)
{
    PRMI_REGISTER_MAP Map = &Device->Map;
    UCHAR Length;
    NTSTATUS Status;

    RtlZeroMemory(Map, sizeof(*Map));
    Status = RmiRead(Device, Register, &Length, sizeof(Length));
    if (!NT_SUCCESS(Status))
        return Status;
    if (Length < 2)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Status = RmiRead(Device, Register + 1, Map->Presence, Length);
    if (!NT_SUCCESS(Status))
        return Status;
    Map->PresenceLength = Length;
    Map->PresenceStart = 1;
    Map->StructureLength = Map->Presence[0];
    if (!Map->StructureLength)
    {
        if (Length < 4)
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        Map->StructureLength = Map->Presence[1] | (Map->Presence[2] << 8);
        Map->PresenceStart = 3;
    }
    if (!Map->StructureLength || Map->StructureLength > sizeof(Map->Structure))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    return RmiRead(Device, Register + 2, Map->Structure, Map->StructureLength);
}

/* Present registers take consecutive addresses, whatever their numbers and sizes */
static
BOOLEAN
RmiFindRegister(
    _In_ const RMI_REGISTER_MAP *Map,
    _In_ ULONG Wanted,
    _Out_ PUCHAR AddressOffset,
    _Out_ PULONG Size)
{
    ULONG Number, Cursor = 0, Bytes, Width, Index, Ordinal = 0;

    for (Number = 0; Number < (Map->PresenceLength - Map->PresenceStart) * 8; ++Number)
    {
        if (!(Map->Presence[Map->PresenceStart + Number / 8] & (1 << (Number % 8))))
            continue;
        for (Width = 1, Bytes = 0; Width <= 4 && !Bytes; Width *= 2)
        {
            if (Cursor + Width > Map->StructureLength)
                return FALSE;
            for (Index = 0; Index < Width; ++Index)
                Bytes |= (ULONG)Map->Structure[Cursor++] << (8 * Index);
        }
        do
        {
            if (Cursor >= Map->StructureLength)
                return FALSE;
        } while (Map->Structure[Cursor++] & 0x80);
        if (Number == Wanted)
        {
            *AddressOffset = (UCHAR)Ordinal;
            *Size = Bytes;
            return Bytes != 0;
        }
        if (Bytes)
            ++Ordinal;
    }
    return FALSE;
}

static
NTSTATUS
RmiFindFunctions(
    _Inout_ PTOUCH_DEVICE Device)
{
    UCHAR Entry[RMI_PDT_ENTRY];
    ULONG Address, Interrupts = 0;
    BOOLEAN F01 = FALSE, F12 = FALSE;
    NTSTATUS Status;

    Status = RmiWrite(Device, RMI_PAGE_SELECT, 0);
    if (!NT_SUCCESS(Status))
        return Status;
    /* Entries run downwards: query, command, control and data base, interrupt count, function number */
    for (Address = RMI_PDT_FIRST; Address >= RMI_PDT_LAST; Address -= RMI_PDT_ENTRY)
    {
        Status = RmiRead(Device, (UCHAR)Address, Entry, sizeof(Entry));
        if (!NT_SUCCESS(Status))
            return Status;
        if (Entry[5] == 0x00 || Entry[5] == 0xFF)
            break;
        if (Entry[5] == 0x01)
        {
            Device->F01Control = Entry[2];
            Device->F01Data = Entry[3];
            F01 = TRUE;
        }
        else if (Entry[5] == 0x12 && (Entry[4] & 7))
        {
            Device->F12Query = Entry[0];
            Device->F12Control = Entry[2];
            Device->F12Data = Entry[3];
            Device->F12InterruptByte = Interrupts / 8;
            Device->F12InterruptMask = (UCHAR)(1 << (Interrupts % 8));
            F12 = TRUE;
        }
        Interrupts += Entry[4] & 7;
    }
    Device->InterruptBytes = (Interrupts + 7) / 8;
    return (F01 && F12 && Device->InterruptBytes <= 4) ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
}

static
NTSTATUS
RmiConfigure(
    _In_ PTOUCH_DEVICE Device)
{
    UCHAR Control, Pending[5];
    ULONG Index;
    NTSTATUS Status;

    for (Index = 0; Index < Device->InterruptBytes; ++Index)
    {
        Status = RmiWrite(Device, (UCHAR)(Device->F01Control + 1 + Index),
                          Index == Device->F12InterruptByte ? Device->F12InterruptMask : 0);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    Status = RmiRead(Device, Device->F01Control, &Control, sizeof(Control));
    if (!NT_SUCCESS(Status))
        return Status;
    Control = (Control & ~RMI_F01_CTRL_SLEEP_MASK) | RMI_F01_CTRL_NO_SLEEP | RMI_F01_CTRL_CONFIGURED;
    Status = RmiWrite(Device, Device->F01Control, Control);
    if (!NT_SUCCESS(Status))
        return Status;
    return RmiRead(Device, Device->F01Data, Pending, 1 + Device->InterruptBytes);
}

static
NTSTATUS
RmiInitialize(
    _Inout_ PTOUCH_DEVICE Device)
{
    UCHAR Info, Offset, Limits[4];
    ULONG Size;
    NTSTATUS Status;

    Status = RmiFindFunctions(Device);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = RmiRead(Device, Device->F12Query, &Info, sizeof(Info));
    if (!NT_SUCCESS(Status))
        return Status;
    if (!(Info & RMI_F12_HAS_DESCRIPTORS))
        return STATUS_NOT_SUPPORTED;

    Status = RmiReadMap(Device, Device->F12Query + 4);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!RmiFindRegister(&Device->Map, 8, &Offset, &Size) || Size < sizeof(Limits))
        return STATUS_NOT_SUPPORTED;
    Status = RmiRead(Device, Device->F12Control + Offset, Limits, sizeof(Limits));
    if (!NT_SUCCESS(Status))
        return Status;
    Device->MaxX = Limits[0] | (Limits[1] << 8);
    Device->MaxY = Limits[2] | (Limits[3] << 8);
    if (!Device->MaxX || !Device->MaxY || Device->MaxX > MAXSHORT || Device->MaxY > MAXSHORT)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Status = RmiReadMap(Device, Device->F12Query + 7);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!RmiFindRegister(&Device->Map, 1, &Offset, &Size) || Size < RMI_F12_OBJECT_SIZE)
        return STATUS_NOT_SUPPORTED;
    Device->ObjectRegister = Device->F12Data + Offset;
    Device->ObjectCount = min(Size / RMI_F12_OBJECT_SIZE, TOUCH_MAX_OBJECTS);
    return RmiConfigure(Device);
}

static
PIRP
TouchTakePendingRead(
    _Inout_ PTOUCH_DEVICE Device)
{
    PLIST_ENTRY Entry;
    PIRP Irp;

    while (!IsListEmpty(&Device->PendingReads))
    {
        Entry = RemoveHeadList(&Device->PendingReads);
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        if (IoSetCancelRoutine(Irp, NULL))
            return Irp;
        /* Its cancel routine is about to run and unlinks it again */
        InitializeListHead(Entry);
    }
    return NULL;
}

static
VOID
TouchQueueReport(
    _Inout_ PTOUCH_DEVICE Device,
    _In_ const TOUCH_REPORT *Report)
{
    PIRP Irp;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Device->QueueLock, &OldIrql);
    Irp = TouchTakePendingRead(Device);
    if (!Irp)
    {
        if (Device->QueueCount == TOUCH_QUEUED_REPORTS)
        {
            Device->QueueHead = (Device->QueueHead + 1) % TOUCH_QUEUED_REPORTS;
            Device->QueueCount--;
        }
        Device->Queue[(Device->QueueHead + Device->QueueCount) % TOUCH_QUEUED_REPORTS] = *Report;
        Device->QueueCount++;
    }
    KeReleaseSpinLock(&Device->QueueLock, OldIrql);
    if (Irp)
    {
        RtlCopyMemory(Irp->UserBuffer, Report, sizeof(*Report));
        Irp->IoStatus.Information = sizeof(*Report);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
}

static
NTSTATUS
TouchPoll(
    _Inout_ PTOUCH_DEVICE Device)
{
    UCHAR State[5], Objects[TOUCH_MAX_OBJECTS * RMI_F12_OBJECT_SIZE];
    TOUCH_REPORT Report;
    BOOLEAN News;
    NTSTATUS Status;

    Status = RmiRead(Device, Device->F01Data, State, 1 + Device->InterruptBytes);
    if (!NT_SUCCESS(Status))
        return Status;
    if (State[0] & RMI_F01_STATUS_UNCONFIGURED)
    {
        DPRINT1("qcomtouch: the controller restarted, setting it up again\n");
        Device->Contacts.Held = 0;
        return RmiConfigure(Device);
    }
    News = (State[1 + Device->F12InterruptByte] & Device->F12InterruptMask) != 0;
    if (News)
    {
        Status = RmiRead(Device, Device->ObjectRegister, Objects, Device->ObjectCount * RMI_F12_OBJECT_SIZE);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    if (TouchBuildReport(&Device->Contacts, News ? Objects : NULL, Device->ObjectCount, Device->MaxX, Device->MaxY,
                         KeQueryInterruptTime(), &Report))
    {
        TouchQueueReport(Device, &Report);
    }
    return STATUS_SUCCESS;
}

/* The fingers on the screen are lifted first. The settings survive. */
static
VOID
TouchSleepController(
    _Inout_ PTOUCH_DEVICE Device)
{
    UCHAR Nothing[TOUCH_MAX_OBJECTS * RMI_F12_OBJECT_SIZE] = { 0 };
    TOUCH_REPORT Report;
    UCHAR Control;
    NTSTATUS Status;

    if (TouchBuildReport(&Device->Contacts, Nothing, Device->ObjectCount, Device->MaxX, Device->MaxY,
                         KeQueryInterruptTime(), &Report))
    {
        TouchQueueReport(Device, &Report);
    }
    Status = RmiRead(Device, Device->F01Control, &Control, sizeof(Control));
    if (NT_SUCCESS(Status))
    {
        Control = (Control & ~(RMI_F01_CTRL_SLEEP_MASK | RMI_F01_CTRL_NO_SLEEP)) | RMI_F01_CTRL_SENSOR_SLEEP;
        Status = RmiWrite(Device, Device->F01Control, Control);
    }
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomtouch: the controller does not go to sleep: %lx\n", Status);
}

static
NTSTATUS
NTAPI
TouchDisplayChanged(
    _In_ LPCGUID Setting,
    _In_reads_bytes_(Length) PVOID Value,
    _In_ ULONG Length,
    _Inout_opt_ PVOID Context)
{
    PTOUCH_DEVICE Device = Context;

    UNREFERENCED_PARAMETER(Setting);
    ASSERT(Device);
    if (Length == sizeof(ULONG))
    {
        InterlockedExchange(&Device->DisplayOff, *(PULONG)Value == PowerMonitorOff);
        KeSetEvent(&Device->DisplayEvent, IO_NO_INCREMENT, FALSE);
    }
    return STATUS_SUCCESS;
}

/* TODO: wait for the attention line instead of polling once a driver for the SDM670 pin controller exists */
static
VOID
NTAPI
TouchWorker(
    _In_ PVOID Context)
{
    PTOUCH_DEVICE Device = Context;
    PVOID Events[2] = { &Device->StopEvent, &Device->DisplayEvent };
    LARGE_INTEGER Interval;
    BOOLEAN Asleep = FALSE;
    NTSTATUS Status;

    Interval.QuadPart = -(LONGLONG)TOUCH_POLL_MS * 10000;
    for (;;)
    {
        Status = KeWaitForMultipleObjects(RTL_NUMBER_OF(Events), Events, WaitAny, Executive, KernelMode, FALSE,
                                          Asleep ? NULL : &Interval, NULL);
        if (Status == STATUS_WAIT_0)
            break;
        if (InterlockedOr(&Device->DisplayOff, 0) != 0)
        {
            if (!Asleep)
                TouchSleepController(Device);
            Asleep = TRUE;
            continue;
        }
        if (Asleep)
        {
            Status = RmiConfigure(Device);
            if (!NT_SUCCESS(Status))
                DPRINT1("qcomtouch: the controller does not wake: %lx\n", Status);
            Asleep = FALSE;
        }
        Status = TouchPoll(Device);
        if (!NT_SUCCESS(Status) && Device->Errors++ < 5)
            DPRINT1("qcomtouch: reading the controller failed: %lx\n", Status);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
NTSTATUS
TouchStartClocks(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Bus,
    _In_ ULONG EngineIndex)
{
    const UCHAR *Clocks;
    ULONG Length, Controller, Size;
    PULONG Vote;
    NTSTATUS Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    PUCHAR Gcc;

    Clocks = FdtGetProperty(&Tree->Fdt, Bus, "clocks", &Length);
    if (!Clocks || Length < sizeof(ULONG))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Controller = FdtDriverFindPhandle(Tree, FdtReadBigEndian32(Clocks));
    if (Controller == FDT_NO_NODE)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Gcc = FdtDriverMapReg(Tree, Controller, 0, NULL, &Size);
    if (!Gcc)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (Size >= GCC_APCS_CLOCK_VOTE + sizeof(ULONG))
    {
        Vote = (PULONG)(Gcc + GCC_APCS_CLOCK_VOTE);
        Status = Sdm670ClockVote(Vote, GCC_QUP1_AHB_VOTES | GCC_QUP1_ENGINE_VOTE(EngineIndex), 0, NULL);
        KeStallExecutionProcessor(200);
    }
    MmUnmapIoSpace(Gcc, Size);
    return Status;
}

/* TODO: the firmware has to leave the touch supply, reset line and I2C pins on: they need PMIC and pin drivers */
static
NTSTATUS
TouchStartBus(
    _Inout_ PTOUCH_DEVICE Device)
{
    ULONG Bus, Wrapper, Address;
    ULONG64 Base, Size, WrapperBase;
    FDT_DRIVER_TREE Tree;
    NTSTATUS Status;

    Status = FdtDriverOpen(Device->Pdo, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    Bus = FdtDriverFindParentNode(&Tree, Tree.Node);
    Wrapper = Bus == FDT_NO_NODE ? FDT_NO_NODE : FdtDriverFindParentNode(&Tree, Bus);
    if (Wrapper == FDT_NO_NODE || !FdtReadU32(&Tree.Fdt, Tree.Node, "reg", &Address) || Address > 0x7F ||
        !FdtDriverReadReg(&Tree, Bus, 0, &Base, &Size) || !FdtDriverReadReg(&Tree, Wrapper, 0, &WrapperBase, &Size))
    {
        goto Done;
    }
    if (WrapperBase != QUP1_WRAPPER_BASE || Base < QUP1_ENGINE_BASE ||
        Base >= QUP1_ENGINE_BASE + QUP1_ENGINES * QUP_ENGINE_SIZE)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Done;
    }
    Device->Address = (UCHAR)Address;
    Status = TouchStartClocks(&Tree, Bus, (ULONG)(Base - QUP1_ENGINE_BASE) / QUP_ENGINE_SIZE);
    if (!NT_SUCCESS(Status))
        goto Done;
    Device->Engine = FdtDriverMapReg(&Tree, Bus, 0, NULL, &Device->EngineSize);
    if (!Device->Engine || Device->EngineSize < QUP_ENGINE_SIZE)
        Status = STATUS_INSUFFICIENT_RESOURCES;
    else
        Status = GeniInitialize(Device);

Done:
    FdtDriverClose(&Tree);
    return Status;
}

static
VOID
TouchStop(
    _Inout_ PTOUCH_DEVICE Device)
{
    PIRP Irp;
    KIRQL OldIrql;

    if (Device->DisplayWatch)
        PoUnregisterPowerSettingCallback(Device->DisplayWatch);
    Device->DisplayWatch = NULL;
    if (Device->Thread)
    {
        KeSetEvent(&Device->StopEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Device->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Device->Thread);
        Device->Thread = NULL;
    }
    for (;;)
    {
        KeAcquireSpinLock(&Device->QueueLock, &OldIrql);
        Device->Started = FALSE;
        Irp = TouchTakePendingRead(Device);
        KeReleaseSpinLock(&Device->QueueLock, OldIrql);
        if (!Irp)
            break;
        Irp->IoStatus.Status = STATUS_DEVICE_NOT_CONNECTED;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
    if (Device->Engine)
        MmUnmapIoSpace(Device->Engine, Device->EngineSize);
    Device->Engine = NULL;
}

static
NTSTATUS
TouchStart(
    _Inout_ PTOUCH_DEVICE Device)
{
    HANDLE Thread;
    ULONG Attempt;
    NTSTATUS Status;

    ASSERT(!Device->Started && !Device->Engine);
    Status = TouchStartBus(Device);
    if (!NT_SUCCESS(Status))
        goto Failed;
    /* The controller needs up to 200 ms after its supply comes on */
    for (Attempt = 0; Attempt < 5; ++Attempt)
    {
        Status = RmiInitialize(Device);
        if (NT_SUCCESS(Status))
            break;
        TouchSleep(50);
    }
    if (!NT_SUCCESS(Status))
        goto Failed;

    KeInitializeEvent(&Device->StopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Device->DisplayEvent, SynchronizationEvent, FALSE);
    Device->DisplayOff = FALSE;
    Device->Errors = 0;
    Device->QueueHead = Device->QueueCount = 0;
    RtlZeroMemory(&Device->Contacts, sizeof(Device->Contacts));
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, TouchWorker, Device);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = ObReferenceObjectByHandle(Thread, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&Device->Thread, NULL);
    ASSERT(NT_SUCCESS(Status));
    ZwClose(Thread);
    Device->Started = TRUE;
    Status = PoRegisterPowerSettingCallback(NULL, &TouchGuidConsoleDisplayState, TouchDisplayChanged, Device,
                                            &Device->DisplayWatch);
    if (!NT_SUCCESS(Status))
    {
        Device->DisplayWatch = NULL;
        DPRINT1("qcomtouch: touches go on while the display is off: %lx\n", Status);
    }
    DPRINT1("qcomtouch: ready, %u x %u, %lu contacts\n", Device->MaxX, Device->MaxY, Device->ObjectCount);
    return STATUS_SUCCESS;

Failed:
    DPRINT1("qcomtouch: start failed: %lx\n", Status);
    TouchStop(Device);
    return Status;
}

static
VOID
NTAPI
TouchCancelRead(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PTOUCH_DEVICE Device = TouchGetDevice(DeviceObject);
    KIRQL OldIrql;

    IoReleaseCancelSpinLock(Irp->CancelIrql);
    KeAcquireSpinLock(&Device->QueueLock, &OldIrql);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
    KeReleaseSpinLock(&Device->QueueLock, OldIrql);
    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

static
NTSTATUS
TouchComplete(
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
TouchReadReport(
    _Inout_ PTOUCH_DEVICE Device,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    TOUCH_REPORT Report;
    KIRQL OldIrql;

    if (!Irp->UserBuffer || Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(Report))
        return TouchComplete(Irp, STATUS_INVALID_BUFFER_SIZE, 0);
    KeAcquireSpinLock(&Device->QueueLock, &OldIrql);
    if (!Device->Started)
    {
        KeReleaseSpinLock(&Device->QueueLock, OldIrql);
        return TouchComplete(Irp, STATUS_DEVICE_NOT_READY, 0);
    }
    if (Device->QueueCount)
    {
        Report = Device->Queue[Device->QueueHead];
        Device->QueueHead = (Device->QueueHead + 1) % TOUCH_QUEUED_REPORTS;
        Device->QueueCount--;
        KeReleaseSpinLock(&Device->QueueLock, OldIrql);
        RtlCopyMemory(Irp->UserBuffer, &Report, sizeof(Report));
        return TouchComplete(Irp, STATUS_SUCCESS, sizeof(Report));
    }
    IoMarkIrpPending(Irp);
    InsertTailList(&Device->PendingReads, &Irp->Tail.Overlay.ListEntry);
    IoSetCancelRoutine(Irp, TouchCancelRead);
    if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL))
    {
        RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
        KeReleaseSpinLock(&Device->QueueLock, OldIrql);
        TouchComplete(Irp, STATUS_CANCELLED, 0);
        return STATUS_PENDING;
    }
    KeReleaseSpinLock(&Device->QueueLock, OldIrql);
    return STATUS_PENDING;
}

static
NTSTATUS
TouchCompleteWithData(
    _Inout_ PIRP Irp,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    if (!Irp->UserBuffer || Stack->Parameters.DeviceIoControl.OutputBufferLength < Length)
        return TouchComplete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
    RtlCopyMemory(Irp->UserBuffer, Data, Length);
    return TouchComplete(Irp, STATUS_SUCCESS, Length);
}

static
NTSTATUS
NTAPI
TouchInternalDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PTOUCH_DEVICE Device = TouchGetDevice(DeviceObject);
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_HID_READ_REPORT:
            return TouchReadReport(Device, Irp);

        case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        {
            HID_DESCRIPTOR Descriptor;

            RtlZeroMemory(&Descriptor, sizeof(Descriptor));
            Descriptor.bLength = sizeof(Descriptor);
            Descriptor.bDescriptorType = HID_HID_DESCRIPTOR_TYPE;
            Descriptor.bcdHID = 0x0111;
            Descriptor.bNumDescriptors = 1;
            Descriptor.DescriptorList[0].bReportType = HID_REPORT_DESCRIPTOR_TYPE;
            Descriptor.DescriptorList[0].wReportLength = TOUCH_DESCRIPTOR_SIZE;
            return TouchCompleteWithData(Irp, &Descriptor, sizeof(Descriptor));
        }

        case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        {
            UCHAR Descriptor[TOUCH_DESCRIPTOR_SIZE];

            TouchBuildDescriptor(Device->MaxX, Device->MaxY, Descriptor);
            return TouchCompleteWithData(Irp, Descriptor, sizeof(Descriptor));
        }

        case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        {
            HID_DEVICE_ATTRIBUTES Attributes;

            RtlZeroMemory(&Attributes, sizeof(Attributes));
            Attributes.Size = sizeof(Attributes);
            Attributes.VendorID = 0x06CB; /* Synaptics */
            return TouchCompleteWithData(Irp, &Attributes, sizeof(Attributes));
        }

        case IOCTL_HID_GET_FEATURE:
        {
            PHID_XFER_PACKET Packet = Irp->UserBuffer;
            PTOUCH_LIMIT_REPORT Limit;

            if (!Packet || !Packet->reportBuffer || Packet->reportId != TOUCH_LIMIT_REPORT_ID ||
                Packet->reportBufferLen < sizeof(*Limit))
            {
                return TouchComplete(Irp, STATUS_INVALID_PARAMETER, 0);
            }
            Limit = (PTOUCH_LIMIT_REPORT)Packet->reportBuffer;
            Limit->ReportId = TOUCH_LIMIT_REPORT_ID;
            Limit->MaximumCount = (UCHAR)Device->ObjectCount;
            return TouchComplete(Irp, STATUS_SUCCESS, sizeof(*Limit));
        }

        case IOCTL_HID_ACTIVATE_DEVICE:
        case IOCTL_HID_DEACTIVATE_DEVICE:
            return TouchComplete(Irp, STATUS_SUCCESS, 0);

        default:
            return TouchComplete(Irp, STATUS_NOT_SUPPORTED, 0);
    }
}

static
NTSTATUS
NTAPI
TouchPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PTOUCH_DEVICE Device = TouchGetDevice(DeviceObject);
    NTSTATUS Status;

    switch (IoGetCurrentIrpStackLocation(Irp)->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = IoForwardIrpSynchronously(Device->LowerDevice, Irp) ? Irp->IoStatus.Status : STATUS_UNSUCCESSFUL;
            if (NT_SUCCESS(Status))
                Status = TouchStart(Device);
            return TouchComplete(Irp, Status, Irp->IoStatus.Information);

        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
        case IRP_MN_REMOVE_DEVICE:
            TouchStop(Device);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        default:
            break;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Device->LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
TouchPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(TouchGetDevice(DeviceObject)->LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
TouchSystemControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(TouchGetDevice(DeviceObject)->LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
TouchCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return TouchComplete(Irp, STATUS_SUCCESS, 0);
}

static
NTSTATUS
NTAPI
TouchAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PHID_DEVICE_EXTENSION HidExtension = DeviceObject->DeviceExtension;
    PTOUCH_DEVICE Device = HidExtension->MiniDeviceExtension;

    UNREFERENCED_PARAMETER(DriverObject);
    RtlZeroMemory(Device, sizeof(*Device));
    Device->LowerDevice = HidExtension->NextDeviceObject;
    Device->Pdo = HidExtension->PhysicalDeviceObject;
    KeInitializeSpinLock(&Device->QueueLock);
    InitializeListHead(&Device->PendingReads);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
TouchUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    HID_MINIDRIVER_REGISTRATION Registration;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TouchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TouchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = TouchInternalDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = TouchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = TouchPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = TouchSystemControl;
    DriverObject->DriverExtension->AddDevice = TouchAddDevice;
    DriverObject->DriverUnload = TouchUnload;

    RtlZeroMemory(&Registration, sizeof(Registration));
    Registration.Revision = HID_REVISION;
    Registration.DriverObject = DriverObject;
    Registration.RegistryPath = RegistryPath;
    Registration.DeviceExtensionSize = sizeof(TOUCH_DEVICE);
    Registration.DevicesArePolled = FALSE;
    return HidRegisterMinidriver(&Registration);
}
