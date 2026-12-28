/*
 * PROJECT:     LiberNT Qualcomm Bluetooth
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sargo WCN3990 power, GENI UART and controller firmware
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcah4.h"
#include <libernt/drivers/sdm670power.h>
#include <libernt/drivers/fdtdrv.h>
#include "h4.h"
#include "firmware.h"

#define NDEBUG
#include <debug.h>

#define READ(Base, Offset) READ_REGISTER_ULONG((Base) + (Offset) / 4)
#define WRITE(Base, Offset, Value) WRITE_REGISTER_ULONG((Base) + (Offset) / 4, (Value))
#define QCA_ACTIVE 0x1001
#define QCA_START (1u << 27)
#define QCA_CLOCK_VOTES 0x100c0



static BOOLEAN
QcaWait(PULONG Base, ULONG Offset, ULONG Mask, ULONG Expected)
{
    ULONG Count;

    for (Count = 0; Count < 5000; Count++)
    {
        if ((READ(Base, Offset) & Mask) == Expected)
            return TRUE;
        KeStallExecutionProcessor(5);
    }
    return FALSE;
}

BOOLEAN
QcaSend(PULONG Port, const UCHAR *Data, ULONG Length)
{
    ULONG Offset, Word, Count;
    ULONGLONG Start = KeQueryInterruptTime();

    ASSERT(Length && Length <= 1029);
    WRITE(Port, 0x618, MAXULONG);
    WRITE(Port, 0x270, Length);
    WRITE(Port, 0x600, QCA_START);
    for (Offset = 0; Offset < Length; Offset += Count)
    {
        while ((READ(Port, 0x800) & 0xfffffffu) >= 16)
        {
            if (KeQueryInterruptTime() - Start >= 5000000)
                return FALSE;
            KeStallExecutionProcessor(10);
        }
        Word = 0;
        Count = min(4u, Length - Offset);
        RtlCopyMemory(&Word, Data + Offset, Count);
        WRITE(Port, 0x700, Word);
    }
    return QcaWait(Port, 0x610, 1, 1);
}

static BOOLEAN
QcaWrite(PULONG Port, ULONG Word, ULONG Length)
{
    ASSERT(Length == 1 || Length == 4);
    return QcaSend(Port, (const UCHAR *)&Word, Length);
}

static NTSTATUS
QcaCommand(PULONG Port, ULONG Opcode, QCA_EVENT *Event)
{
    ULONG Count, Fifo, Word, Bytes, Index;
    QCA_RESULT Result;
    ULONG Complete = 0;
    ULONGLONG Start = KeQueryInterruptTime();



    if (Opcode == 0xfc00)
    {
        static const UCHAR Version[] = {1, 0, 0xfc, 1, 0x19};
        if (!QcaSend(Port, Version, sizeof(Version)))
            return STATUS_IO_TIMEOUT;
    }
    else if (Opcode != QCA_TLV_REPLY && !QcaWrite(Port, 1 | (Opcode << 8), 4))
        return STATUS_IO_TIMEOUT;
    /* Several long packets of its debug log may come before the answer */
    for (Count = 0; Count < 10000 && KeQueryInterruptTime() - Start < 50000000; Count++)
    {
        Fifo = READ(Port, 0x804);
        if (!(Fifo & 0x1ffffff))
        {
            FdtDriverGetSystemIo()->Sleep(1);
            continue;
        }
        Bytes = 4;
        if ((Fifo & 0x81ffffff) == 0x80000001 && (Fifo & 0x70000000))
            Bytes = (Fifo >> 28) & 7;
        if (Bytes > 4)
            return STATUS_DEVICE_DATA_ERROR;
        Word = READ(Port, 0x780);
        for (Index = 0; Index < Bytes; Index++, Word >>= 8)
        {
            Result = QcaConsume(Event, (UCHAR)Word, Opcode);
            if (Result == QcaComplete)
                Complete = 1;
            if (Result == QcaWake && !QcaWrite(Port, 0xfc, 1))
                return STATUS_IO_TIMEOUT;
            if (Result == QcaInvalid || Result == QcaRejected)
                return STATUS_DEVICE_PROTOCOL_ERROR;
        }
        if (Fifo & 0x80000000)
            WRITE(Port, 0x648, 1u << 27);
        /* The next reader expects the start of a packet */
        if (Complete && !Event->InAcl)
            return STATUS_SUCCESS;
    }
    DPRINT1("qcah4: RX timeout irq %08lx ios %08lx status %08lx\n",
             READ(Port, 0x640), READ(Port, 0x908), READ(Port, 0x040));
    return STATUS_IO_TIMEOUT;
}

#define QCA_FOLDER L"\\SystemRoot\\System32\\drivers\\qca\\"

static NTSTATUS
QcaLoad(PCWSTR Name, PUCHAR *Buffer, PULONG Size)
{
    UNICODE_STRING Path;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    FILE_STANDARD_INFORMATION Info;
    HANDLE File;
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    RtlInitUnicodeString(&Path, Name);
    InitializeObjectAttributes(&Attributes, &Path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwOpenFile(&File, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &Attributes, &Io, FILE_SHARE_READ, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ZwQueryInformationFile(File, &Io, &Info, sizeof(Info), FileStandardInformation);
    if (NT_SUCCESS(Status))
    {
        if (Info.EndOfFile.QuadPart <= 0 || Info.EndOfFile.QuadPart > 0x100000)
            Status = STATUS_INVALID_IMAGE_FORMAT;
        else
        {
            *Size = Info.EndOfFile.LowPart;
            *Buffer = ExAllocatePoolWithTag(PagedPool, *Size, QCA_TAG);
            if (!*Buffer)
                Status = STATUS_INSUFFICIENT_RESOURCES;
            else
            {
                Status = ZwReadFile(File, NULL, NULL, NULL, &Io, *Buffer, *Size, NULL, NULL);
                if (NT_SUCCESS(Status) && Io.Information != *Size)
                    Status = STATUS_END_OF_FILE;
            }
        }
    }
    ZwClose(File);
    return Status;
}

static NTSTATUS
QcaDownload(PULONG Port, QCA_EVENT *Event, const UCHAR *Data, ULONG Size, BOOLEAN Patch)
{
    UCHAR Segment[249] = {1, 0, 0xfc, 0, 0x1e};
    ULONG Offset, Count;
    NTSTATUS Status;

    for (Offset = 0; Offset < Size; Offset += Count)
    {
        Count = min(Size - Offset, 243u);
        Segment[3] = (UCHAR)(Count + 2);
        Segment[5] = (UCHAR)Count;
        RtlCopyMemory(Segment + 6, Data + Offset, Count);
        if (!QcaSend(Port, Segment, Count + 6))
        {
            DPRINT1("qcah4: TLV TX failed at %lu ios %lx\n", Offset, READ(Port, 0x908));
            return STATUS_IO_TIMEOUT;
        }
        if (!Patch || Offset + Count == Size)
        {
            Status = QcaCommand(Port, QCA_TLV_REPLY, Event);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("qcah4: TLV response at %lu status %lx event %x %x %x %x %x\n",
                        Offset, Status, Event->Bytes[1], Event->Bytes[2], Event->Bytes[3],
                        Event->Bytes[4], Event->Bytes[5]);
                return Status;
            }
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
QcaFirmware(PULONG Port, QCA_EVENT *Event, const UCHAR *Address)
{
    PUCHAR Patch = NULL, Nvm = NULL;
    ULONG PatchSize = 0, NvmSize = 0;
    NTSTATUS Status;

    if (QcaGet32(Event->Bytes + 5) != 10 || QcaGet16(Event->Bytes + 11) != 0x201 ||
        QcaGet32(Event->Bytes + 13) != 0x40010214)
        return STATUS_NOT_SUPPORTED;
    Status = QcaLoad(QCA_FOLDER L"crbtfw21.tlv", &Patch, &PatchSize);
    if (NT_SUCCESS(Status))
        Status = QcaLoad(QCA_FOLDER L"crnv21.bin", &Nvm, &NvmSize);
    if (NT_SUCCESS(Status) && (!QcaPatchValid(Patch, PatchSize, 10, 0x201) ||
                               !QcaPrepareNvm(Nvm, NvmSize, Address)))
        Status = STATUS_INVALID_IMAGE_FORMAT;
    if (NT_SUCCESS(Status))
    {
        DPRINT("qcah4: RAM patch %lu bytes\n", PatchSize);
        Status = QcaDownload(Port, Event, Patch, PatchSize, TRUE);
    }
    if (NT_SUCCESS(Status))
    {
        DPRINT("qcah4: NVM %lu bytes\n", NvmSize);
        Status = QcaDownload(Port, Event, Nvm, NvmSize, FALSE);
    }
    if (Patch)
        ExFreePoolWithTag(Patch, QCA_TAG);
    if (Nvm)
        ExFreePoolWithTag(Nvm, QCA_TAG);
    return Status;
}

static NTSTATUS
QcaIdentify(PULONG Port, ULONG Sampling, const UCHAR *Address)
{
    QCA_EVENT Event = {0};
    NTSTATUS Status;
    ULONG Divider = 7372800 / Sampling / 115200;
    PCFDT_DRIVER_IO Io = FdtDriverGetSystemIo();

    DPRINT("qcah4: startup sampling %lu divider %lu\n", Sampling, Divider);
    WRITE(Port, 0x614, 0);
    WRITE(Port, 0x644, 0);
    WRITE(Port, 0x028, 0x7f);
    WRITE(Port, 0x024, 0x7f);
    WRITE(Port, 0x020, 1);
    WRITE(Port, 0x258, 0);
    WRITE(Port, 0x254, 0);
    WRITE(Port, 0x260, 0x4380e);
    WRITE(Port, 0x264, 0xc3e0e);
    WRITE(Port, 0x284, 0x4380e);
    WRITE(Port, 0x288, 0xc3e0e);
    WRITE(Port, 0x268, 8);
    WRITE(Port, 0x28c, 8);
    WRITE(Port, 0x26c, 0);
    WRITE(Port, 0x280, 0);
    WRITE(Port, 0x294, 160);
    WRITE(Port, 0x2a4, 0);
    WRITE(Port, 0x2a8, 0);
    WRITE(Port, 0x25c, 2);
    WRITE(Port, 0x048, (Divider * 48 << 4) | 1);
    if (!QcaWrite(Port, 0xc0, 1))
        return STATUS_IO_TIMEOUT;
    Io->Sleep(10);
    WRITE(Port, 0x048, (Divider << 4) | 1);
    WRITE(Port, 0x04c, (Divider << 4) | 1);
    if (!QcaWrite(Port, 0xfc, 1))
        return STATUS_IO_TIMEOUT;
    Io->Sleep(100);
    WRITE(Port, 0x25c, 0);
    /* The radio pauses at this many of the 16 words, and reads may be a clock tick apart */
    WRITE(Port, 0x814, 12);
    WRITE(Port, 0x648, MAXULONG);
    WRITE(Port, 0x630, QCA_START);
    Status = QcaCommand(Port, 0xfc00, &Event);
    if (!NT_SUCCESS(Status))
        return Status;
    DPRINT("qcah4: product %08x patch %04x ROM %04x SoC %08x\n",
            QcaGet32(Event.Bytes + 5), QcaGet16(Event.Bytes + 9),
            QcaGet16(Event.Bytes + 11), QcaGet32(Event.Bytes + 13));
    Status = QcaFirmware(Port, &Event, Address);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = QcaCommand(Port, 0x0c03, &Event);
    if (NT_SUCCESS(Status))
        Status = QcaCommand(Port, 0x1009, &Event);
    if (NT_SUCCESS(Status) && RtlCompareMemory(Event.Bytes + 7, Address, 6) != 6)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    if (NT_SUCCESS(Status))
        Status = QcaCommand(Port, 0x1001, &Event);
    if (NT_SUCCESS(Status))
        DPRINT("qcah4: HCI %u revision %04x manufacturer %04x subversion %04x\n",
                 Event.Bytes[7], Event.Bytes[8] | (Event.Bytes[9] << 8),
                 Event.Bytes[11] | (Event.Bytes[12] << 8),
                 Event.Bytes[13] | (Event.Bytes[14] << 8));
    if (NT_SUCCESS(Status))
        Status = QcaCommand(Port, 0x1003, &Event);
    if (NT_SUCCESS(Status))
    {
        DPRINT("qcah4: LMP features %02x %02x %02x %02x %02x %02x %02x %02x\n",
                Event.Bytes[7], Event.Bytes[8], Event.Bytes[9], Event.Bytes[10],
                Event.Bytes[11], Event.Bytes[12], Event.Bytes[13], Event.Bytes[14]);
        Status = QcaCommand(Port, 0x1005, &Event);
    }
    if (NT_SUCCESS(Status))
        DPRINT("qcah4: ACL MTU %u packets %u\n", Event.Bytes[7] | (Event.Bytes[8] << 8),
                Event.Bytes[10] | (Event.Bytes[11] << 8));
    return Status;
}

static const ULONG Settings[] = {
    0x028, 0x024, 0x048, 0x04c, 0x258, 0x254, 0x260, 0x264,
    0x284, 0x288, 0x268, 0x28c, 0x26c, 0x280, 0x294, 0x2a4,
    0x2a8, 0x25c, 0x814, 0x270, 0x614, 0x644
};

C_ASSERT(RTL_NUMBER_OF(Settings) == QCA_REGISTER_COUNT);

static NTSTATUS
QcaConfigure(QCA_DEVICE *Dev, PULONG Wrapper, const UCHAR *Address)
{
    static const ULONG Pull[] = {0, 1, 3, 0};
    PULONG Gcc = Dev->Gcc, Pins = Dev->Pins, Port = Dev->Port;
    ULONG Index, Votes;
    NTSTATUS Status = STATUS_DEVICE_NOT_READY;

    Votes = READ(Gcc, 0x5200c);
    if ((Votes & QCA_CLOCK_VOTES) != QCA_CLOCK_VOTES)
        return STATUS_DEVICE_NOT_READY;
    if (!QcaWait(Gcc, 0x17004, 1u << 31, 0) ||
        !QcaWait(Gcc, 0x17008, 1u << 31, 0) ||
        !QcaWait(Gcc, 0x17750, 1u << 31, 0))
        return Status;
    if ((READ(Port, 0x800) & 0xfffffff) ||
        ((READ(Port, 0x068) >> 8) & 255) != 2 ||
        (READ(Port, 0x040) & QCA_ACTIVE) ||
        (READ(Port, 0x804) & 0x1ffffff) ||
        (READ(Gcc, 0x17754) & 1))
        return Status;

    for (Index = 0; Index < 4; Index++)
        Dev->Clock[Index] = READ(Gcc, 0x17758 + Index * 4);
    Dev->ClockSaved = TRUE;
    WRITE(Gcc, 0x1775c, 384);
    WRITE(Gcc, 0x17760, ~(15625u - 384) & 0xffff);
    WRITE(Gcc, 0x17764, ~15625u & 0xffff);
    WRITE(Gcc, 0x17758, (Dev->Clock[0] & ~0x371fu) | 0x2601);
    WRITE(Gcc, 0x17754, READ(Gcc, 0x17754) | 1);
    if (!QcaWait(Gcc, 0x17754, 1, 0))
        return STATUS_IO_TIMEOUT;
    for (Index = 0; Index < 4; Index++)
    {
        Dev->Mux[Index] = READ(Pins, Index * 4096);
        WRITE(Pins, Index * 4096, (Dev->Mux[Index] & ~0x3ffu) | 4 | Pull[Index]);
    }
    for (Index = 0; Index < RTL_NUMBER_OF(Settings); Index++)
        Dev->Saved[Index] = READ(Port, Settings[Index]);
    Dev->Sampling = READ(Wrapper, 4) >= 0x20050000 ? 16 : 32;
    Dev->Configured = TRUE;
    return QcaIdentify(Port, Dev->Sampling, Address);
}

static NTSTATUS
QcaStopUart(QCA_DEVICE *Dev)
{
    PULONG Pins = Dev->Pins, Port = Dev->Port;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    if (READ(Port, 0x040) & 1)
        WRITE(Port, 0x604, 2);
    if (READ(Port, 0x040) & 0x1000)
        WRITE(Port, 0x634, 2);
    if (!QcaWait(Port, 0x040, QCA_ACTIVE, 0))
        Status = STATUS_IO_TIMEOUT;
    else
    {
        WRITE(Port, 0x25c, 2);
        WRITE(Port, 0x048, (48 * (7372800 / Dev->Sampling / 115200) << 4) | 1);
        if (!QcaWrite(Port, 0xc0, 1))
            Status = STATUS_IO_TIMEOUT;
        FdtDriverGetSystemIo()->Sleep(10);
    }
    WRITE(Port, 0x618, MAXULONG);
    WRITE(Port, 0x648, MAXULONG);
    for (Index = 0; Index < RTL_NUMBER_OF(Settings); Index++)
        WRITE(Port, Settings[Index], Dev->Saved[Index]);
    for (Index = 0; Index < 4; Index++)
        WRITE(Pins, Index * 4096, Dev->Mux[Index]);
    Dev->Configured = FALSE;
    return Status;
}

static NTSTATUS
QcaRestoreClock(QCA_DEVICE *Dev)
{
    PULONG Gcc = Dev->Gcc;
    ULONG Index;

    Dev->ClockSaved = FALSE;
    for (Index = 0; Index < 4; Index++)
        WRITE(Gcc, 0x17758 + Index * 4, Dev->Clock[Index]);
    WRITE(Gcc, 0x17754, READ(Gcc, 0x17754) | 1);
    return QcaWait(Gcc, 0x17754, 1, 0) ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
}

NTSTATUS
QcaClose(QCA_DEVICE *Dev)
{
    PCFDT_DRIVER_IO Io = FdtDriverGetSystemIo();
    NTSTATUS Status = STATUS_SUCCESS;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (Dev->Configured)
        Status = QcaStopUart(Dev);
    if (Dev->ClockSaved && !NT_SUCCESS(QcaRestoreClock(Dev)))
        Status = STATUS_IO_TIMEOUT;
    if (Dev->AddedVotes)
    {
        if (!NT_SUCCESS(Sdm670ClockVote(Dev->Gcc + 0x5200c / 4, 0, Dev->AddedVotes, NULL)))
            Status = STATUS_DEVICE_BUSY;
        Dev->AddedVotes = 0;
    }
    if (Dev->Port)
        Io->Unmap(Dev->Port, 0x4000);
    if (Dev->Pins)
        Io->Unmap(Dev->Pins, 0x4000);
    if (Dev->Gcc)
        Io->Unmap(Dev->Gcc, 0x53000);
    Dev->Port = Dev->Pins = Dev->Gcc = NULL;
    return Status;
}

NTSTATUS
QcaOpen(QCA_DEVICE *Dev)
{
    PCFDT_DRIVER_IO Io = FdtDriverGetSystemIo();
    FDT_DRIVER_TREE Tree;
    PULONG Wrapper;
    PUCHAR Requests;
    const VOID *Board;
    const UCHAR *Mac;
    UCHAR Address[6];
    ULONG Length;
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    Status = FdtDriverOpenByAddress("qca,wcn3990", 0x898000, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Board = FdtGetProperty(&Tree.Fdt, FdtRootNode(&Tree.Fdt), "compatible", &Length);
    if (!Board || !FdtStringListContains(Board, Length, "google,sargo"))
        Status = STATUS_NOT_SUPPORTED;
    Mac = FdtGetProperty(&Tree.Fdt, Tree.Node, "local-bd-address", &Length);
    if (!Mac || Length != sizeof(Address) || !(Mac[0] | Mac[1] | Mac[2] | Mac[3] | Mac[4] | Mac[5]))
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    else
        RtlCopyMemory(Address, Mac, sizeof(Address));
    FdtDriverClose(&Tree);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT(!Dev->Configured);
    ASSERT(!Dev->ClockSaved);
    ASSERT(!Dev->AddedVotes);
    ASSERT(Dev->Port == NULL);
    Dev->Configured = FALSE;
    Dev->ClockSaved = FALSE;
    Dev->AddedVotes = 0;
    Dev->Gcc = Io->Map(0x100000, 0x53000);
    Dev->Pins = Io->Map(0x3d2d000, 0x4000);
    Wrapper = Io->Map(0x8c0000, 0x1000);
    Dev->Port = Io->Map(0x898000, 0x4000);
    Requests = Io->Map(0x179e0000, 0x10000);
    Status = STATUS_INSUFFICIENT_RESOURCES;
    if (Dev->Gcc && Dev->Pins && Wrapper && Dev->Port && Requests)
    {
        Status = Sdm670ClockVote(Dev->Gcc + 0x5200c / 4, QCA_CLOCK_VOTES, 0, &Dev->AddedVotes);
        if (NT_SUCCESS(Status))
            Status = Sdm670RadioPower(Requests, TRUE);
        if (NT_SUCCESS(Status))
            Status = QcaConfigure(Dev, Wrapper, Address);
    }
    if (Requests)
        Io->Unmap(Requests, 0x10000);
    if (Wrapper)
        Io->Unmap(Wrapper, 0x1000);
    if (!NT_SUCCESS(Status))
        QcaClose(Dev);
    return Status;
}
