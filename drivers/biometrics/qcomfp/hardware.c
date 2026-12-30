/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Secure calls, caches, pins and the protected storage
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <initguid.h>
#include "device.h"
#include <libernt/drivers/fdtdrv.h>

#define NDEBUG
#include <debug.h>

#define SECURE_FAST_64              0x40000000
#define SECURE_INTERRUPTED          1
#define PROGRAM_NAME                "fpctzappfingerprint"
#define KEEPER_NAME                 "keymaster64"

/* Both lines are in the north block of the pins */
#define PIN_BLOCK                   0x500000
#define PIN_SPACING                 0x1000
#define PIN_SPAN                    0x8
#define PIN_CONFIG                  0
#define PIN_VALUE                   4
#define PIN_CONFIG_OUTPUT           0x200
#define PIN_OUTPUT_HIGH             2
#define PIN_INPUT                   1

static
ULONG_PTR
NTAPI
QfpCleanProcessor(
    _In_ ULONG_PTR Context);

static
VOID
QfpSecureCall(
    _In_ PQFP_CLIENT Client,
    _In_ ULONG Function,
    _In_ ULONG Description,
    _In_reads_(4) const ULONG64 *Registers,
    _Out_ PQFP_ANSWER Answer)
{
    register ULONG64 x0 __asm__("x0");
    register ULONG64 x1 __asm__("x1");
    register ULONG64 x2 __asm__("x2");
    register ULONG64 x3 __asm__("x3");
    register ULONG64 x4 __asm__("x4");
    register ULONG64 x5 __asm__("x5");
    register ULONG64 x6 __asm__("x6");
    register ULONG64 x7 __asm__("x7");

    UNREFERENCED_PARAMETER(Client);
    /* Unwritten lines in any cache can end in a protection fault while the secure world runs */
    KeIpiGenericCall(QfpCleanProcessor, 0);
    x0 = Function | SECURE_FAST_64;
    x6 = 0;
    /* The secure firmware gives the processor back for interrupts: x6 names the call to resume */
    do
    {
        x1 = Description;
        x2 = Registers[0];
        x3 = Registers[1];
        x4 = Registers[2];
        x5 = Registers[3];
        x7 = 0;
        __asm__ __volatile__(
            "dsb sy\n\tsmc #0"
            : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
            :
            : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    } while (x0 == SECURE_INTERRUPTED);
    Answer->Error = (LONG64)x0;
    Answer->Result = (LONG64)x1;
    Answer->Type = x2;
    Answer->Data = x3;
}

static
VOID
QfpSync(
    _In_ PQFP_CLIENT Client,
    _In_ PVOID Address,
    _In_ ULONG Length)
{
    ULONG_PTR Line, Position, End = (ULONG_PTR)Address + Length;
    ULONG64 Type;

    UNREFERENCED_PARAMETER(Client);
    __asm__ __volatile__("mrs %0, ctr_el0" : "=r"(Type));
    Line = (ULONG_PTR)4 << ((Type >> 16) & 0xF);
    for (Position = (ULONG_PTR)Address & ~(Line - 1); Position < End; Position += Line)
        __asm__ __volatile__("dc civac, %0" : : "r"(Position) : "memory");
    __asm__ __volatile__("dsb sy" : : : "memory");
}

/* By set and way, since the lines meant here belong to memory that has no address in this world */
static
ULONG_PTR
NTAPI
QfpCleanProcessor(
    _In_ ULONG_PTR Context)
{
    ULONG64 Levels, Geometry, Level, Set, Way, Sets, Ways, LineShift, WayShift;

    UNREFERENCED_PARAMETER(Context);
    __asm__ __volatile__("dsb sy\n\tmrs %0, clidr_el1" : "=r"(Levels));
    for (Level = 0; Level < ((Levels >> 24) & 7); ++Level)
    {
        if (((Levels >> (3 * Level)) & 7) < 2)
            continue;
        __asm__ __volatile__("msr csselr_el1, %1\n\tisb\n\tmrs %0, ccsidr_el1" : "=r"(Geometry) : "r"(Level << 1));
        LineShift = (Geometry & 7) + 4;
        Ways = (Geometry >> 3) & 0x3FF;
        Sets = (Geometry >> 13) & 0x7FFF;
        WayShift = Ways ? __builtin_clz((ULONG)Ways) : 0;
        for (Way = 0; Way <= Ways; ++Way)
        {
            for (Set = 0; Set <= Sets; ++Set)
                __asm__ __volatile__("dc cisw, %0" : : "r"((Way << WayShift) | (Set << LineShift) | (Level << 1)) : "memory");
        }
    }
    __asm__ __volatile__("dsb sy\n\tisb" : : : "memory");
    return 0;
}

/* Each processor has caches of its own */
static
VOID
QfpSyncAll(
    _In_ PQFP_CLIENT Client)
{
    UNREFERENCED_PARAMETER(Client);
    KeIpiGenericCall(QfpCleanProcessor, 0);
}

static
NTSTATUS
QfpOpenStorage(
    _Inout_ PQFP_DEVICE Device)
{
    UNICODE_STRING Name;
    NTSTATUS Status;
    PWSTR Links;

    if (Device->Storage)
        return STATUS_SUCCESS;
    Status = IoGetDeviceInterfaces(&GUID_DEVINTERFACE_QCOM_PROTECTED_STORAGE, NULL, 0, &Links);
    if (!NT_SUCCESS(Status))
        return Status;
    RtlInitUnicodeString(&Name, Links);
    Status = Name.Length ? IoGetDeviceObjectPointer(&Name, FILE_READ_ATTRIBUTES, &Device->StorageFile, &Device->Storage) :
                           STATUS_DEVICE_NOT_READY;
    ExFreePool(Links);
    if (!NT_SUCCESS(Status))
        Device->Storage = NULL;
    return Status;
}

static
NTSTATUS
QfpProtected(
    _In_ PQFP_CLIENT Client,
    _In_reads_bytes_(FrameCount * QFP_FRAME_SIZE) PUCHAR Frames,
    _In_ ULONG FrameCount,
    _Out_writes_bytes_(AnswerCount * QFP_FRAME_SIZE) PUCHAR Answer,
    _In_ ULONG AnswerCount)
{
    PQFP_DEVICE Device = Client->Context;
    ULONG Size = FIELD_OFFSET(QCOM_PROTECTED_REQUEST, Frames) + FrameCount * QFP_FRAME_SIZE;
    PQCOM_PROTECTED_REQUEST Request;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;

    PAGED_CODE();
    if (AnswerCount > QCOM_PROTECTED_ANSWER_LIMIT)
        return STATUS_INVALID_PARAMETER;
    Status = QfpOpenStorage(Device);
    if (!NT_SUCCESS(Status))
        return Status;
    Request = ExAllocatePoolWithTag(NonPagedPoolNx, Size, QFP_TAG);
    if (!Request)
        return STATUS_INSUFFICIENT_RESOURCES;
    Request->FrameCount = FrameCount;
    Request->AnswerCount = AnswerCount;
    RtlCopyMemory(Request->Frames, Frames, FrameCount * QFP_FRAME_SIZE);
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_QCOM_PROTECTED_STORAGE, Device->Storage, Request, Size, Answer,
                                        AnswerCount * QFP_FRAME_SIZE, TRUE, &Event, &IoStatus);
    if (Irp)
    {
        Status = IoCallDriver(Device->Storage, Irp);
        if (Status == STATUS_PENDING)
        {
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = IoStatus.Status;
        }
        if (NT_SUCCESS(Status) && IoStatus.Information != AnswerCount * QFP_FRAME_SIZE)
            Status = STATUS_DEVICE_PROTOCOL_ERROR;
    }
    else
        Status = STATUS_INSUFFICIENT_RESOURCES;
    ExFreePoolWithTag(Request, QFP_TAG);
    return Status;
}

static
PUCHAR
QfpMapPin(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_z_ PCSTR Property)
{
    PHYSICAL_ADDRESS Address;
    ULONG64 Phandle, Pin, Base, Size;
    const VOID *Value;
    ULONG Length, Node;

    Value = FdtGetProperty(&Tree->Fdt, Tree->Node, Property, &Length);
    if (!Value || !FdtReadCells(Value, Length, 0, 1, &Phandle) || !FdtReadCells(Value, Length, 1, 1, &Pin))
        return NULL;
    Node = FdtDriverFindPhandle(Tree, (ULONG)Phandle);
    if (Node == FDT_NO_NODE || !FdtDriverReadReg(Tree, Node, 0, &Base, &Size) || PIN_BLOCK + (Pin + 1) * PIN_SPACING > Size)
        return NULL;
    Address.QuadPart = Base + PIN_BLOCK + Pin * PIN_SPACING;
    return MmMapIoSpace(Address, PIN_SPAN, MmNonCached);
}

NTSTATUS
QfpMapPins(
    _Inout_ PQFP_DEVICE Device,
    _In_ PDEVICE_OBJECT Physical)
{
    FDT_DRIVER_TREE Tree;
    NTSTATUS Status = FdtDriverOpen(Physical, &Tree);

    if (!NT_SUCCESS(Status))
        return Status;
    Device->ResetPin = QfpMapPin(&Tree, "reset-gpios");
    Device->LinePin = QfpMapPin(&Tree, "irq-gpios");
    FdtDriverClose(&Tree);
    if (Device->ResetPin && Device->LinePin)
        return STATUS_SUCCESS;
    QfpUnmapPins(Device);
    return STATUS_DEVICE_CONFIGURATION_ERROR;
}

VOID
QfpUnmapPins(
    _Inout_ PQFP_DEVICE Device)
{
    if (Device->ResetPin)
        MmUnmapIoSpace(Device->ResetPin, PIN_SPAN);
    if (Device->LinePin)
        MmUnmapIoSpace(Device->LinePin, PIN_SPAN);
    Device->ResetPin = Device->LinePin = NULL;
}

BOOLEAN
QfpLineIsHigh(
    _In_ PQFP_DEVICE Device)
{
    return (READ_REGISTER_ULONG((PULONG)(Device->LinePin + PIN_VALUE)) & PIN_INPUT) != 0;
}

static
VOID
QfpResetSensor(
    _In_ PQFP_DEVICE Device)
{
    LARGE_INTEGER Delay = { .QuadPart = -50000 };
    PULONG Value = (PULONG)(Device->ResetPin + PIN_VALUE);

    WRITE_REGISTER_ULONG(Value, PIN_OUTPUT_HIGH);
    WRITE_REGISTER_ULONG((PULONG)(Device->ResetPin + PIN_CONFIG), PIN_CONFIG_OUTPUT);
    KeStallExecutionProcessor(50);
    WRITE_REGISTER_ULONG(Value, 0);
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    WRITE_REGISTER_ULONG(Value, PIN_OUTPUT_HIGH);
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}

static
NTSTATUS
QfpStartProgram(
    _Inout_ PQFP_SENSOR Sensor)
{
    ULONG HeaderSize, Size;
    PUCHAR Image;
    NTSTATUS Status;

    Status = QfpFindApplication(&Sensor->Client, PROGRAM_NAME, &Sensor->Finger);
    if (Status != STATUS_NOT_FOUND)
        return Status;
    Status = QfpReadProgram(&Image, &HeaderSize, &Size);
    if (!NT_SUCCESS(Status))
        return Status;
    QfpSync(&Sensor->Client, Image, Size);
    DPRINT("qcomfp: loading on processor %lu\n", KeGetCurrentProcessorNumber());
    Status = QfpStartApplication(&Sensor->Client, MmGetPhysicalAddress(Image).QuadPart, HeaderSize, Size, &Sensor->Finger);
    DPRINT("qcomfp: loaded %lx on processor %lu\n", Status, KeGetCurrentProcessorNumber());
    QfpFreeProgram(Image);
    return Status;
}

NTSTATUS
QfpHardwareStart(
    _Inout_ PQFP_DEVICE Device)
{
    PHYSICAL_ADDRESS Lowest = { 0 }, Highest, Boundary = { 0 };
    PQFP_CLIENT Client = &Device->Sensor.Client;
    NTSTATUS Status;

    PAGED_CODE();
    RtlZeroMemory(&Device->Sensor, sizeof(Device->Sensor));
    Highest.QuadPart = MAXULONG;
    Client->Call = QfpSecureCall;
    Client->Sync = QfpSync;
    Client->SyncAll = QfpSyncAll;
    Client->Protected = QfpProtected;
    Client->Context = Device;
    Client->Area = MmAllocateContiguousMemorySpecifyCache(QFP_AREA_SIZE, Lowest, Highest, Boundary, MmCached);
    Client->Database = ExAllocatePoolWithTag(PagedPool, QFP_DATABASE_LIMIT, QFP_TAG);
    if (!Client->Area || !Client->Database)
        return STATUS_INSUFFICIENT_RESOURCES;
    Client->AreaPhysical = MmGetPhysicalAddress(Client->Area).QuadPart;

    Status = QfpFindApplication(Client, KEEPER_NAME, &Device->Sensor.Keeper);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomfp: no key keeper in the secure world: %lx\n", Status);
        return Status;
    }
    Status = QfpRegisterListeners(Client);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomfp: the secure world takes no listeners: %lx\n", Status);
        return Status;
    }
    Device->Listening = TRUE;
    DPRINT("qcomfp: listeners ready\n");
    Status = QfpStartProgram(&Device->Sensor);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomfp: the secure program does not start: %lx\n", Status);
        return Status;
    }
    QfpResetSensor(Device);
    DPRINT("qcomfp: sensor reset, line %u\n", QfpLineIsHigh(Device));
    Status = QfpFingerStart(&Device->Sensor);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomfp: the sensor does not answer: %lx, line %u\n", Status, QfpLineIsHigh(Device));
        return Status;
    }
    DPRINT("qcomfp: sensor started\n");
    Status = QfpKeeperStart(&Device->Sensor);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomfp: no key from the key keeper: %lx\n", Status);
        return Status;
    }
    DPRINT("qcomfp: key passed on\n");
    Status = QfpReadDatabase(Client);
    if (NT_SUCCESS(Status))
        Status = QfpFingerLoad(&Device->Sensor);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomfp: the fingers cannot be loaded: %lx\n", Status);
    return Status;
}

VOID
QfpHardwareStop(
    _Inout_ PQFP_DEVICE Device)
{
    PQFP_CLIENT Client = &Device->Sensor.Client;

    if (Device->Sensor.Finger)
        (VOID)QfpStopApplication(Client, Device->Sensor.Finger);
    if (Device->Listening)
        QfpRemoveListeners(Client);
    Device->Listening = FALSE;
    if (Client->Area)
        MmFreeContiguousMemorySpecifyCache(Client->Area, QFP_AREA_SIZE, MmCached);
    if (Client->Database)
        ExFreePoolWithTag(Client->Database, QFP_TAG);
    if (Device->StorageFile)
        ObDereferenceObject(Device->StorageFile);
    Device->StorageFile = NULL;
    Device->Storage = NULL;
    RtlZeroMemory(&Device->Sensor, sizeof(Device->Sensor));
}
