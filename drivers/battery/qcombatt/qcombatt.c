/*
 * PROJECT:     LiberNT Qualcomm PMIC Battery Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Battery miniclass driver for the fuel gauge and the charger in Qualcomm's PM660 power chip
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#include <wmistr.h>
#include <wmilib.h>
#include <ntpoapi.h>
#include <initguid.h>
#include <batclass.h>
#include <poclass.h>
#include <libernt/drivers/acpi/acpithermal.h>
#include <libernt/drivers/qcomspmi.h>

#define NDEBUG
#include <debug.h>

#define QCOMBATT_TAG                1
#define QCOMBATT_ALERT_PERCENT      5
#define QCOMBATT_READ_TRIES         3
#define QCOMBATT_LEVEL_TRIES        5
/* On external power, a battery that gives no more than this does not count as discharging */
#define QCOMBATT_IDLE_MICROAMPS     100000

/* Charger */
#define CHARGER_STATUS              0x06
#define CHARGER_STATE(v)            ((v) & 7)
#define CHARGER_STATE_TAPER         4
#define CHARGER_STATE_CHANGED       (1 << 1)
/* The switch stops the charger when it is set, and only while the source bit is clear */
#define CHARGER_SWITCH              0x42
#define CHARGER_SWITCH_OFF          (1 << 0)
#define CHARGER_CONFIG              0x51
#define CHARGER_CONFIG_NO_SWITCH    (1 << 7)
#define CHARGER_CURRENT             0x61
#define CHARGER_CURRENT_STEP        25
#define CHARGER_VOLTAGE             0x70
#define CHARGER_VOLTAGE_CODE(mv)    ((UCHAR)(((mv) * 10 - 34875) / 75))
#define USB_PLUGGED                 (1 << 4)
#define USB_PORT_CHANGED            (1 << 7)
/* Four bytes: as a consumer, as a supply, two more */
#define USB_PORT_STATUS             0x0B
#define PORT_CONSUMER(s)            ((s)[1] & 0xF)
#define PORT_CONSUMER_PLAIN         (1 << 3)
#define PORT_CONSUMER_MARKED_CABLE  (1 << 2)
#define PORT_IS_SUPPLY(s)           (((s)[3] & (1 << 7)) != 0)
#define USB_SUSPEND                 0x40
#define USB_SUSPEND_INPUT           (1 << 0)
#define USB_PORT_CONFIG             0x58
#define PORT_CONFIG_FACTORY_MODE    (1 << 5)
#define PORT_CONFIG_LEAVE_ON_VCONN  (1 << 1)
#define USB_PORT_CONFIG_2           0x59
#define PORT_CONFIG_2_1600_MV       (1 << 6)
#define PORT_CONFIG_2_OFFER_1500_MA (1 << 0)
#define USB_PORT_CONFIG_3           0x5A
#define PORT_CONFIG_3_LEGACY        ((1 << 6) | (1 << 5))
#define PORT_CONFIG_3_TRY_CONSUMER  (1 << 2)
#define USB_OPTIONS                 0x62
#define USB_OPTIONS_DETECT_CHARGER  (1 << 3)
#define USB_PORT_INTERRUPTS         0x67
#define PORT_INTERRUPT_STATE        (1 << 2)
#define USB_PORT_CONTROL            0x68
#define PORT_CONTROL_VCONN_SOFTWARE (1 << 4)
#define PORT_CONTROL_VCONN          (1 << 3)
/* All clear: the port takes either role */
#define PORT_CONTROL_ROLE           7
#define MISC_POWER_PATH             0x0B
#define POWER_PATH_USB              ((1 << 4) | (1 << 0))
#define MISC_BOOST_OUTPUT           0xA2
#define BOOST_OUTPUT_5100_MV        (1 << 0)
#define DC_SOFT_START               0xC1
#define SOFT_START_MASK             7
#define SOFT_START_SLOW             3

/* The converter that makes 5 V for the USB port from the battery */
#define BOOST_STATUS                0x09
#define BOOST_STATUS_STARTED        (1 << 3)
/* In the realtime status: the chip turned it off because of too much current */
#define BOOST_TRIPPED               (1 << 2)
#define BOOST_SWITCH                0x40
#define BOOST_ON                    (1 << 0)
#define BOOST_LIMIT                 0x52
#define BOOST_LIMIT_MASK            7
#define BOOST_LIMIT_CODE(ma)        ((ma) / 250 - 1)
#define BOOST_CONFIG                0x53
#define BOOST_CONFIG_BY_HARDWARE    (1 << 1)
#define BOOST_ENGINE                0xC0
#define BOOST_ENGINE_FULL_RATE      (1 << 0)
#define BOOST_POLLS                 15
#define PORT_DEBOUNCE_READS         10
#define PORT_DEBOUNCE_MICROSECONDS  15000
#define PORT_DISCHARGE_POLLS        20

/* Fuel gauge */
#define SOC_LEVEL                   0x09
#define SOC_LEVEL_FULL              255
#define SOC_LEVEL_CHANGED           (1 << 3)
#define INFO_PRESENCE               0x07
#define INFO_PRESENCE_MISSING       7
#define INFO_TEMPERATURE            0x50
#define INFO_TEMPERATURE_MASK       0x7FF
#define INFO_VOLTAGE                0xA0
#define INFO_CURRENT                0xA2
#define VOLTAGE_NANOVOLTS           122070
#define CURRENT_NANOAMPS            488281

/* The gauge's memory, in words of 4 bytes, behind a window that it shares with its own processor */
#define MEMORY_REQUEST              0x50
#define MEMORY_REQUEST_ACCESS       (1 << 7)
#define MEMORY_REQUEST_INTERLEAVED  (1 << 5)
#define MEMORY_CONTROL              0x51
#define MEMORY_READY                0x54
#define MEMORY_READY_BIT            (1 << 1)
#define MEMORY_ERRORS               0x55
#define MEMORY_STATE                0x56
#define MEMORY_BEAT                 0x57
#define MEMORY_BEAT_MASK            0xF
#define MEMORY_ADDRESS_LOW          0x61
#define MEMORY_ADDRESS_HIGH         0x62
#define MEMORY_DATA                 0x67
#define MEMORY_TRIES                3
#define MEMORY_POLLS                20
#define WORD_NOMINAL_CAPACITY       58
#define WORD_LEARNED_CAPACITY       74
#define WORD_CYCLES                 75
#define WORD_CYCLES_COUNT           4
#define WORD_PROFILE                79
#define WORD_PROFILE_LOADED         (1UL << 24)

#define DEFAULT_MILLIVOLTS          3850

/* Android takes the battery for empty at 3.3 V. It is checked here too, since the gauge can be wrong or lose its settings */
#define EMPTY_MILLIVOLTS            3300
#define LAST_MILLIVOLTS             3100
#define EMPTY_LEAVE_MILLIVOLTS      3500
#define EMPTY_POINTS                4
#define WATCH_SECONDS               10
#define WATCH_LOW_SECONDS           2
#define WATCH_LOW_MILLIVOLTS        3500
#define WATCH_FAILURES              6

/* Tenths of a kelvin. Android shuts down at 68 degrees Celsius */
#define CELSIUS_TENTHS(c)           (2732 + (c) * 10)
#define HOT_SHUTDOWN                CELSIUS_TENTHS(68)

#define CHARGE_TIERS                3
#define CHARGE_TIER_MARGIN          20

/* A battery that stays warm and full ages fast: Android lets it drain to 80 percent and holds it there */
#define DEFEND_MILLIVOLTS           4270
#define DEFEND_LEAVE_MILLIVOLTS     4250
#define DEFEND_TEMPERATURE          CELSIUS_TENTHS(35)
#define DEFEND_SECONDS              (6 * 60 * 60)
#define DEFEND_HIGH_PERCENT         80
#define DEFEND_LOW_PERCENT          79
#define DEFEND_END_TEMPERATURE      CELSIUS_TENTHS(28)
#define DEFEND_END_LATE_TEMPERATURE CELSIUS_TENTHS(29)
#define DEFEND_END_LATE_SECONDS     (4 * 60 * 60)
#define DEFEND_END_PERCENT          50

typedef enum _QCOMBATT_BLOCK
{
    BlockCharger,
    BlockUsb,
    BlockLevel,
    /* The blocks above interrupt */
    BlockMisc,
    BlockInfo,
    BlockMemory,
    BlockBoost,
    BlockDc,
    BlockCount
} QCOMBATT_BLOCK;

#define QCOMBATT_INTERRUPT_BLOCKS   BlockMisc

static const USHORT QcomBattAddresses[BlockCount] = { 0x1000, 0x1300, 0x4000, 0x1600, 0x4100, 0x4400, 0x1100, 0x1400 };
static const UCHAR QcomBattRising[QCOMBATT_INTERRUPT_BLOCKS] =
{
    CHARGER_STATE_CHANGED, USB_PLUGGED | USB_PORT_CHANGED, SOC_LEVEL_CHANGED
};
static const UCHAR QcomBattFalling[QCOMBATT_INTERRUPT_BLOCKS] = { 0, USB_PLUGGED, 0 };

typedef struct _QCOMBATT_CHARGE_ZONE
{
    ULONG Below;
    /* For each tier of voltage; none stops at the tier before */
    USHORT MilliAmps[CHARGE_TIERS];
} QCOMBATT_CHARGE_ZONE, *PQCOMBATT_CHARGE_ZONE;

/* What Android allows the 3000 mAh battery of the Pixel 3a, from its device tree. Outside the zones it does not charge */
static const USHORT QcomBattChargeVoltages[CHARGE_TIERS] = { 4200, 4300, 4400 };
#define CHARGE_COLDEST              CELSIUS_TENTHS(0)
#define CHARGE_HYSTERESIS           10
static const QCOMBATT_CHARGE_ZONE QcomBattChargeZones[] =
{
    { CELSIUS_TENTHS(10), {  875,  300,    0 } },
    { CELSIUS_TENTHS(20), { 1475,  875,  875 } },
    { CELSIUS_TENTHS(42), { 2950, 2050, 1475 } },
    { CELSIUS_TENTHS(46), { 2350, 1475, 1475 } },
    { CELSIUS_TENTHS(48), { 1475, 1475,    0 } },
    { CELSIUS_TENTHS(55), {  875,    0,    0 } },
};
#define CHARGE_NO_ZONE              RTL_NUMBER_OF(QcomBattChargeZones)

typedef struct _QCOMBATT_SETTING
{
    UCHAR Block;
    UCHAR Register;
    UCHAR Mask;
    UCHAR Value;
} QCOMBATT_SETTING;

/*
 * The firmware lets the port only take power. These let it also give power, which the driver switches on and off. The
 * role comes last, and the reverse order gives the port back.
 */
static const QCOMBATT_SETTING QcomBattPortSettings[] =
{
    { BlockBoost, BOOST_CONFIG, BOOST_CONFIG_BY_HARDWARE, 0 },
    { BlockBoost, BOOST_LIMIT, BOOST_LIMIT_MASK, BOOST_LIMIT_CODE(250) },
    { BlockMisc, MISC_BOOST_OUTPUT, BOOST_OUTPUT_5100_MV, BOOST_OUTPUT_5100_MV },
    { BlockDc, DC_SOFT_START, SOFT_START_MASK, SOFT_START_SLOW },
    { BlockUsb, USB_PORT_INTERRUPTS, MAXUCHAR, PORT_INTERRUPT_STATE },
    { BlockUsb, USB_PORT_CONFIG, PORT_CONFIG_FACTORY_MODE | PORT_CONFIG_LEAVE_ON_VCONN, 0 },
    { BlockUsb, USB_PORT_CONFIG_2, PORT_CONFIG_2_1600_MV | PORT_CONFIG_2_OFFER_1500_MA, PORT_CONFIG_2_1600_MV },
    { BlockUsb, USB_PORT_CONFIG_3, PORT_CONFIG_3_LEGACY | PORT_CONFIG_3_TRY_CONSUMER, PORT_CONFIG_3_TRY_CONSUMER },
    { BlockUsb, USB_PORT_CONTROL, PORT_CONTROL_VCONN_SOFTWARE | PORT_CONTROL_VCONN | PORT_CONTROL_ROLE,
      PORT_CONTROL_VCONN_SOFTWARE },
};

typedef struct _QCOMBATT_READING
{
    BOOLEAN Plugged;
    BOOLEAN Online;
    UCHAR ChargerState;
    UCHAR Level;
    ULONG MilliVolts;
    /* Positive into the battery */
    LONG MicroAmps;
    ULONG Temperature;
} QCOMBATT_READING, *PQCOMBATT_READING;

typedef struct _QCOMBATT_EXTENSION
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Lower;
    PDEVICE_OBJECT Pdo;
    IO_REMOVE_LOCK RemoveLock;
    PVOID ClassData;
    WMILIB_CONTEXT Wmi;
    PKINTERRUPT Interrupt;
    KDPC Dpc;
    /* Guards writes to the interrupting blocks */
    KSPIN_LOCK InterruptLock;
    BOOLEAN Listening;
    QCOM_SPMI_BLOCK Blocks[BlockCount];

    /* Guards reads of the chip and the average */
    FAST_MUTEX Lock;
    ULONG AverageDrain;

    ULONG NominalMilliVolts;
    ULONG DesignCapacity;
    ULONG FullCapacity;
    ULONG Cycles;

    /* The thread that protects the battery; only it uses the fields up to the next comment */
    PETHREAD Watcher;
    KEVENT Wake;
    BOOLEAN Stopping;
    ULONG EmptyPoints;
    ULONG LastPoints;
    BOOLEAN PoweringOff;
    ULONG Failures;
    BOOLEAN ControlsCharging;
    UCHAR FirmwareCurrent;
    UCHAR FirmwareVoltage;
    ULONG Zone;
    ULONG Tier;
    BOOLEAN Defending;
    ULONGLONG DefendSince;
    BOOLEAN Suspended;
    BOOLEAN ControlsPort;
    /* Too much current; lasts until the device is unplugged */
    BOOLEAN PortFault;
    UCHAR FirmwarePort[RTL_NUMBER_OF(QcomBattPortSettings)];

    volatile BOOLEAN Empty;
    /* The voltage on the port is the phone's own */
    volatile BOOLEAN Supplying;

    /* The thermal zone, through which the system shuts down when the battery is too hot */
    UNICODE_STRING ThermalInterface;
    IO_CSQ ThermalQueue;
    LIST_ENTRY ThermalList;
    KSPIN_LOCK ThermalLock;
} QCOMBATT_EXTENSION, *PQCOMBATT_EXTENSION;

DRIVER_INITIALIZE DriverEntry;
static KSERVICE_ROUTINE QcomBattInterrupt;
static KDEFERRED_ROUTINE QcomBattDpc;
static KSTART_ROUTINE QcomBattWatch;

static UNICODE_STRING QcomBattRegistryPath;

static
NTSTATUS
QcomBattRead(
    _In_ PQCOMBATT_EXTENSION Battery,
    _In_ QCOMBATT_BLOCK Block,
    _In_ UCHAR Register,
    _Out_writes_bytes_all_(Length) PVOID Data,
    _In_ ULONG Length)
{
    ULONG Try;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;

    for (Try = 0; Try < QCOMBATT_READ_TRIES && !NT_SUCCESS(Status); ++Try)
        Status = QcomSpmiRead(&Battery->Blocks[Block], Register, Data, Length);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcombatt: reading %x of block %lx failed: %lx\n", Register, Battery->Blocks[Block].Number, Status);
    return Status;
}

static
VOID
QcomBattSleep(
    _In_ ULONG Microseconds)
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10LL * Microseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static
NTSTATUS
QcomBattWaitForMemory(
    _In_ PQCOMBATT_EXTENSION Battery)
{
    UCHAR Ready;
    ULONG Poll;
    NTSTATUS Status;

    for (Poll = 0; Poll < MEMORY_POLLS; ++Poll)
    {
        KeStallExecutionProcessor(35);
        Status = QcomBattRead(Battery, BlockMemory, MEMORY_READY, &Ready, sizeof(Ready));
        if (!NT_SUCCESS(Status) || (Ready & MEMORY_READY_BIT))
            return Status;
        QcomBattSleep(5000);
    }
    return STATUS_IO_TIMEOUT;
}

static
NTSTATUS
QcomBattFetchWord(
    _In_ PQCOMBATT_EXTENSION Battery,
    _In_ UCHAR Word,
    _Out_ PULONG Value)
{
    PQCOM_SPMI_BLOCK Memory = &Battery->Blocks[BlockMemory];
    UCHAR Before, After, Errors;
    NTSTATUS Status;

    /* Reading, one word at a time */
    Status = QcomSpmiWrite(Memory, MEMORY_CONTROL, 0);
    if (NT_SUCCESS(Status))
        Status = QcomBattWaitForMemory(Battery);
    if (NT_SUCCESS(Status))
        Status = QcomSpmiWrite(Memory, MEMORY_ADDRESS_LOW, Word);
    if (NT_SUCCESS(Status))
        Status = QcomSpmiWrite(Memory, MEMORY_ADDRESS_HIGH, 0);
    if (NT_SUCCESS(Status))
        Status = QcomBattWaitForMemory(Battery);
    if (NT_SUCCESS(Status))
        Status = QcomBattRead(Battery, BlockMemory, MEMORY_BEAT, &Before, sizeof(Before));
    if (NT_SUCCESS(Status))
        Status = QcomBattRead(Battery, BlockMemory, MEMORY_DATA, Value, sizeof(*Value));
    if (NT_SUCCESS(Status))
        Status = QcomBattRead(Battery, BlockMemory, MEMORY_BEAT, &After, sizeof(After));
    if (NT_SUCCESS(Status))
        Status = QcomBattRead(Battery, BlockMemory, MEMORY_ERRORS, &Errors, sizeof(Errors));
    if (!NT_SUCCESS(Status))
        return Status;
    if (Errors)
        return STATUS_IO_DEVICE_ERROR;
    /* The gauge wrote its results in between */
    return ((Before ^ After) & MEMORY_BEAT_MASK) ? STATUS_RETRY : STATUS_SUCCESS;
}

static
NTSTATUS
QcomBattReadWord(
    _In_ PQCOMBATT_EXTENSION Battery,
    _In_ UCHAR Word,
    _Out_ PULONG Value)
{
    PQCOM_SPMI_BLOCK Memory = &Battery->Blocks[BlockMemory];
    UCHAR Request, State[2];
    ULONG Try;
    NTSTATUS Status = STATUS_RETRY, Released;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    *Value = 0;
    for (Try = 0; Try < MEMORY_TRIES && Status == STATUS_RETRY; ++Try)
    {
        Status = QcomBattRead(Battery, BlockMemory, MEMORY_REQUEST, &Request, sizeof(Request));
        if (NT_SUCCESS(Status))
            Status = QcomBattRead(Battery, BlockMemory, MEMORY_ERRORS, State, sizeof(State));
        if (!NT_SUCCESS(Status))
            return Status;
        /* TODO: clear an error that an earlier user of the window left behind */
        if ((Request & MEMORY_REQUEST_ACCESS) || State[0] || (State[1] & 0xF) != (State[1] >> 4))
            return STATUS_DEVICE_BUSY;

        Status = QcomSpmiWrite(Memory, MEMORY_REQUEST, MEMORY_REQUEST_ACCESS | MEMORY_REQUEST_INTERLEAVED);
        if (NT_SUCCESS(Status))
            Status = QcomBattFetchWord(Battery, Word, Value);
        Released = QcomSpmiWrite(Memory, MEMORY_REQUEST, 0);
        if (!NT_SUCCESS(Released))
            DPRINT1("qcombatt: the gauge's memory was not released: %lx\n", Released);
        QcomBattSleep(40);
    }
    return Status;
}

static
ULONG
QcomBattMilliwattHours(
    _In_ PQCOMBATT_EXTENSION Battery,
    _In_ ULONG MilliampHours)
{
    return (ULONG)((ULONG64)MilliampHours * Battery->NominalMilliVolts / 1000);
}

/* None of these change while the system runs, and the battery works without them */
static
VOID
QcomBattReadHistory(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    ULONG Nominal, Learned, Profile, Cycles, Index, Sum = 0;

    if (!NT_SUCCESS(QcomBattReadWord(Battery, WORD_PROFILE, &Profile)) ||
        !NT_SUCCESS(QcomBattReadWord(Battery, WORD_NOMINAL_CAPACITY, &Nominal)) ||
        !NT_SUCCESS(QcomBattReadWord(Battery, WORD_LEARNED_CAPACITY, &Learned)))
    {
        DPRINT1("qcombatt: the gauge's memory cannot be read\n");
        return;
    }
    if (!(Profile & WORD_PROFILE_LOADED))
    {
        /* TODO: load the battery's profile, which the gauge loses with an empty battery */
        DPRINT1("qcombatt: the gauge has no battery profile, the charge level is a guess until Android ran\n");
        return;
    }
    Nominal &= MAXUSHORT;
    Learned &= MAXUSHORT;
    /* The gauge's software only trusts a learned capacity within half of the nominal one; zero means none */
    if (Learned >= Nominal / 2 && Learned <= Nominal + Nominal / 2)
        Nominal = Learned;
    if (Nominal)
        Battery->FullCapacity = QcomBattMilliwattHours(Battery, Nominal);

    /* One counter for each eighth of the charge */
    for (Index = 0; Index < WORD_CYCLES_COUNT; ++Index)
    {
        if (!NT_SUCCESS(QcomBattReadWord(Battery, (UCHAR)(WORD_CYCLES + Index), &Cycles)))
            return;
        Sum += (Cycles & MAXUSHORT) + (Cycles >> 16);
    }
    Battery->Cycles = Sum / (2 * WORD_CYCLES_COUNT);
}

static
NTSTATUS
QcomBattCheckPresence(
    _In_ PQCOMBATT_EXTENSION Battery)
{
    UCHAR Presence;
    NTSTATUS Status = QcomBattRead(Battery, BlockInfo, INFO_PRESENCE, &Presence, sizeof(Presence));

    return NT_SUCCESS(Status) && !(Presence & INFO_PRESENCE_MISSING) ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}

static
NTSTATUS
QcomBattReadLevel(
    _In_ PQCOMBATT_EXTENSION Battery,
    _Out_ PUCHAR Level)
{
    UCHAR Copies[2];
    ULONG Try;
    NTSTATUS Status;

    *Level = 0;
    for (Try = 0; Try < QCOMBATT_LEVEL_TRIES; ++Try)
    {
        Status = QcomBattRead(Battery, BlockLevel, SOC_LEVEL, Copies, sizeof(Copies));
        if (!NT_SUCCESS(Status))
            return Status;
        if (Copies[0] == Copies[1])
        {
            *Level = Copies[0];
            return STATUS_SUCCESS;
        }
    }
    return STATUS_IO_DEVICE_ERROR;
}

static
NTSTATUS
QcomBattReadAll(
    _In_ PQCOMBATT_EXTENSION Battery,
    _Out_ PQCOMBATT_READING Reading)
{
    UCHAR Path, Charger, Usb;
    USHORT Voltage, Temperature;
    SHORT Current;
    NTSTATUS Status;

    RtlZeroMemory(Reading, sizeof(*Reading));
    Status = QcomBattCheckPresence(Battery);
    if (NT_SUCCESS(Status))
        Status = QcomBattReadLevel(Battery, &Reading->Level);
    if (NT_SUCCESS(Status))
        Status = QcomBattRead(Battery, BlockInfo, INFO_VOLTAGE, &Voltage, sizeof(Voltage));
    if (NT_SUCCESS(Status))
        Status = QcomBattRead(Battery, BlockInfo, INFO_CURRENT, &Current, sizeof(Current));
    if (NT_SUCCESS(Status))
        Status = QcomBattRead(Battery, BlockMisc, MISC_POWER_PATH, &Path, sizeof(Path));
    if (NT_SUCCESS(Status))
        Status = QcomBattRead(Battery, BlockCharger, CHARGER_STATUS, &Charger, sizeof(Charger));
    if (NT_SUCCESS(Status))
        Status = QcomBattRead(Battery, BlockUsb, QCOM_BLOCK_REALTIME_STATUS, &Usb, sizeof(Usb));
    if (NT_SUCCESS(Status))
        Status = QcomBattRead(Battery, BlockInfo, INFO_TEMPERATURE, &Temperature, sizeof(Temperature));
    if (!NT_SUCCESS(Status))
        return Status;
    Reading->Plugged = (Usb & USB_PLUGGED) && !Battery->Supplying;
    /* From quarters to tenths of a kelvin */
    Reading->Temperature = (ULONG)(Temperature & INFO_TEMPERATURE_MASK) * 5 / 2;
    Reading->Online = (Path & POWER_PATH_USB) == POWER_PATH_USB && !Battery->Supplying;
    Reading->ChargerState = CHARGER_STATE(Charger);
    Reading->MilliVolts = (ULONG)((ULONG64)Voltage * VOLTAGE_NANOVOLTS / 1000000);
    /* The gauge counts what leaves the battery */
    Reading->MicroAmps = (LONG)(-(LONG64)Current * CURRENT_NANOAMPS / 1000);
    return STATUS_SUCCESS;
}

static
ULONG
QcomBattPowerState(
    _In_ const QCOMBATT_READING *Reading)
{
    ULONG State;

    if (!Reading->Online)
        return BATTERY_DISCHARGING;
    State = BATTERY_POWER_ON_LINE;
    /* A weak USB port may give less than the phone takes */
    if (Reading->MicroAmps < -QCOMBATT_IDLE_MICROAMPS)
        return State | BATTERY_DISCHARGING;
    return Reading->ChargerState <= CHARGER_STATE_TAPER ? State | BATTERY_CHARGING : State;
}

/* The class reads the same blocks, and the DPC of the interrupt writes to them */
static
NTSTATUS
QcomBattChange(
    _In_ PQCOMBATT_EXTENSION Battery,
    _In_ QCOMBATT_BLOCK Block,
    _In_ UCHAR Register,
    _In_ UCHAR Mask,
    _In_ UCHAR Value)
{
    UCHAR Current = 0, New;
    KIRQL OldIrql;
    NTSTATUS Status;

    ASSERT(Battery->ControlsCharging);
    ASSERT(!(Value & ~Mask));
    ExAcquireFastMutex(&Battery->Lock);
    KeAcquireSpinLock(&Battery->InterruptLock, &OldIrql);
    Status = QcomSpmiRead(&Battery->Blocks[Block], Register, &Current, sizeof(Current));
    New = (Current & ~Mask) | Value;
    if (NT_SUCCESS(Status) && New != Current)
        Status = QcomSpmiWrite(&Battery->Blocks[Block], Register, New);
    KeReleaseSpinLock(&Battery->InterruptLock, OldIrql);
    ExReleaseFastMutex(&Battery->Lock);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcombatt: %x of block %lx not set to %x: %lx\n", Register, Battery->Blocks[Block].Number, New, Status);
    return Status;
}

static
VOID
QcomBattSwitchCharger(
    _In_ PQCOMBATT_EXTENSION Battery,
    _In_ BOOLEAN On)
{
    if (On)
    {
        QcomBattChange(Battery, BlockCharger, CHARGER_SWITCH, CHARGER_SWITCH_OFF, 0);
        QcomBattChange(Battery, BlockCharger, CHARGER_CONFIG, CHARGER_CONFIG_NO_SWITCH, CHARGER_CONFIG_NO_SWITCH);
    }
    else
    {
        QcomBattChange(Battery, BlockCharger, CHARGER_SWITCH, CHARGER_SWITCH_OFF, CHARGER_SWITCH_OFF);
        QcomBattChange(Battery, BlockCharger, CHARGER_CONFIG, CHARGER_CONFIG_NO_SWITCH, 0);
    }
}

/* The phone runs from the battery although the cable is in */
static
VOID
QcomBattSuspendInput(
    _In_ PQCOMBATT_EXTENSION Battery,
    _In_ BOOLEAN Suspend)
{
    QcomBattChange(Battery, BlockUsb, USB_SUSPEND, USB_SUSPEND_INPUT, Suspend ? USB_SUSPEND_INPUT : 0);
    Battery->Suspended = Suspend;
}

/* The firmware's limits always hold too */
static
VOID
QcomBattLimitCharger(
    _In_ PQCOMBATT_EXTENSION Battery,
    _In_ UCHAR Current,
    _In_ UCHAR Voltage)
{
    QcomBattChange(Battery, BlockCharger, CHARGER_VOLTAGE, MAXUCHAR, min(Voltage, Battery->FirmwareVoltage));
    QcomBattChange(Battery, BlockCharger, CHARGER_CURRENT, MAXUCHAR, min(Current, Battery->FirmwareCurrent));
}

static
NTSTATUS
QcomBattReadLocked(
    _In_ PQCOMBATT_EXTENSION Battery,
    _In_ QCOMBATT_BLOCK Block,
    _In_ UCHAR Register,
    _Out_writes_bytes_all_(Length) PVOID Data,
    _In_ ULONG Length)
{
    NTSTATUS Status;

    ExAcquireFastMutex(&Battery->Lock);
    Status = QcomBattRead(Battery, Block, Register, Data, Length);
    ExReleaseFastMutex(&Battery->Lock);
    return Status;
}

static
VOID
QcomBattStopSupply(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    UCHAR Usb;
    ULONG Poll;

    ASSERT(Battery->Supplying);
    QcomBattChange(Battery, BlockBoost, BOOST_LIMIT, BOOST_LIMIT_MASK, BOOST_LIMIT_CODE(250));
    /* The voltage stays the phone's own until this works; the thread tries again */
    if (!NT_SUCCESS(QcomBattChange(Battery, BlockBoost, BOOST_SWITCH, BOOST_ON, 0)))
        return;
    QcomBattChange(Battery, BlockBoost, BOOST_ENGINE, BOOST_ENGINE_FULL_RATE, 0);
    /* What is left of the voltage is not a charger */
    for (Poll = 0; Poll < PORT_DISCHARGE_POLLS; ++Poll)
    {
        if (NT_SUCCESS(QcomBattReadLocked(Battery, BlockUsb, QCOM_BLOCK_REALTIME_STATUS, &Usb, sizeof(Usb))) &&
            !(Usb & USB_PLUGGED))
        {
            break;
        }
        QcomBattSleep(10000);
    }
    QcomBattChange(Battery, BlockUsb, USB_OPTIONS, USB_OPTIONS_DETECT_CHARGER, USB_OPTIONS_DETECT_CHARGER);
    QcomBattSuspendInput(Battery, FALSE);
    Battery->Supplying = FALSE;
}

/* The converter may not start into a large load at a low limit, or trips at a high one, so the limit rises in steps */
static
BOOLEAN
QcomBattStartSupply(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    static const UCHAR Limits[] =
    {
        BOOST_LIMIT_CODE(250), BOOST_LIMIT_CODE(500), BOOST_LIMIT_CODE(1000), BOOST_LIMIT_CODE(1500)
    };
    UCHAR State;
    ULONG Step, Poll;

    ASSERT(!Battery->Supplying);
    Battery->Supplying = TRUE;
    /* The phone must not charge from its own supply, and the search for chargers disturbs the data lines */
    Battery->Suspended = TRUE;
    if (!NT_SUCCESS(QcomBattChange(Battery, BlockUsb, USB_SUSPEND, USB_SUSPEND_INPUT, USB_SUSPEND_INPUT)) ||
        !NT_SUCCESS(QcomBattChange(Battery, BlockUsb, USB_OPTIONS, USB_OPTIONS_DETECT_CHARGER, 0)) ||
        !NT_SUCCESS(QcomBattChange(Battery, BlockBoost, BOOST_ENGINE, BOOST_ENGINE_FULL_RATE, BOOST_ENGINE_FULL_RATE)))
    {
        QcomBattStopSupply(Battery);
        return FALSE;
    }
    for (Step = 0; Step < RTL_NUMBER_OF(Limits); ++Step)
    {
        if (!NT_SUCCESS(QcomBattChange(Battery, BlockBoost, BOOST_LIMIT, BOOST_LIMIT_MASK, Limits[Step])) ||
            !NT_SUCCESS(QcomBattChange(Battery, BlockBoost, BOOST_SWITCH, BOOST_ON, BOOST_ON)))
        {
            break;
        }
        for (Poll = 0; Poll < BOOST_POLLS; ++Poll)
        {
            QcomBattSleep(Poll > 5 ? 9000 : 2000);
            if (!NT_SUCCESS(QcomBattReadLocked(Battery, BlockBoost, BOOST_STATUS, &State, sizeof(State))) ||
                !(State & BOOST_STATUS_STARTED))
            {
                continue;
            }
            if (!NT_SUCCESS(QcomBattChange(Battery, BlockBoost, BOOST_LIMIT, BOOST_LIMIT_MASK, BOOST_LIMIT_CODE(1500))))
                break;
            DPRINT1("qcombatt: 5 V on the USB port, started at limit %u\n", Limits[Step]);
            return TRUE;
        }
        QcomBattChange(Battery, BlockBoost, BOOST_SWITCH, BOOST_ON, 0);
    }
    QcomBattStopSupply(Battery);
    return FALSE;
}

/* Whether a device that takes power is on the port, without debug and audio accessories */
static
NTSTATUS
QcomBattFindConsumer(
    _In_ PQCOMBATT_EXTENSION Battery,
    _Out_ PBOOLEAN Consumer)
{
    UCHAR Port[4], Usb;
    ULONG Read, Reads = Battery->Supplying ? 1 : PORT_DEBOUNCE_READS;
    NTSTATUS Status = STATUS_SUCCESS;

    *Consumer = FALSE;
    for (Read = 0; Read < Reads; ++Read)
    {
        if (Read)
            QcomBattSleep(PORT_DEBOUNCE_MICROSECONDS);
        Status = QcomBattReadLocked(Battery, BlockUsb, USB_PORT_STATUS, Port, sizeof(Port));
        if (!NT_SUCCESS(Status))
            return Status;
        if (!PORT_IS_SUPPLY(Port) ||
            (PORT_CONSUMER(Port) != PORT_CONSUMER_PLAIN && PORT_CONSUMER(Port) != PORT_CONSUMER_MARKED_CABLE))
        {
            return STATUS_SUCCESS;
        }
    }
    if (!Battery->Supplying)
    {
        /* Never against the voltage of another supply */
        Status = QcomBattReadLocked(Battery, BlockUsb, QCOM_BLOCK_REALTIME_STATUS, &Usb, sizeof(Usb));
        if (!NT_SUCCESS(Status) || (Usb & USB_PLUGGED))
            return Status;
    }
    *Consumer = TRUE;
    return STATUS_SUCCESS;
}

static
VOID
QcomBattControlPort(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    BOOLEAN Consumer;
    UCHAR Boost;

    if (!NT_SUCCESS(QcomBattFindConsumer(Battery, &Consumer)))
        return;
    if (!Consumer)
        Battery->PortFault = FALSE;
    if (Battery->Supplying)
    {
        if (!NT_SUCCESS(QcomBattReadLocked(Battery, BlockBoost, QCOM_BLOCK_REALTIME_STATUS, &Boost, sizeof(Boost))))
            return;
        if (Consumer && (Boost & BOOST_TRIPPED))
        {
            DPRINT1("qcombatt: the USB device takes too much current: %x\n", Boost);
            Battery->PortFault = TRUE;
        }
        if (Consumer && !Battery->PortFault && !Battery->Empty)
            return;
        QcomBattStopSupply(Battery);
        DPRINT1("qcombatt: USB port without 5 V\n");
    }
    else if (Consumer && !Battery->PortFault && !Battery->Empty && !QcomBattStartSupply(Battery))
    {
        DPRINT1("qcombatt: the 5 V for the USB port did not start\n");
        Battery->PortFault = TRUE;
    }
}

static
VOID
QcomBattReleasePort(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    const QCOMBATT_SETTING *Setting;
    ULONG Index;

    if (Battery->Supplying)
        QcomBattStopSupply(Battery);
    if (!Battery->ControlsPort)
        return;
    for (Index = RTL_NUMBER_OF(QcomBattPortSettings); Index-- > 0; )
    {
        Setting = &QcomBattPortSettings[Index];
        QcomBattChange(Battery, Setting->Block, Setting->Register, Setting->Mask,
                       Battery->FirmwarePort[Index] & Setting->Mask);
    }
    Battery->ControlsPort = FALSE;
}

static
VOID
QcomBattTakePort(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    const QCOMBATT_SETTING *Setting;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    ASSERT(!Battery->ControlsPort);
    Battery->PortFault = Battery->Supplying = FALSE;
    /* A system that crashed may have left it on */
    if (!NT_SUCCESS(QcomBattChange(Battery, BlockBoost, BOOST_SWITCH, BOOST_ON, 0)))
        return;
    for (Index = 0; Index < RTL_NUMBER_OF(QcomBattPortSettings) && NT_SUCCESS(Status); ++Index)
    {
        Setting = &QcomBattPortSettings[Index];
        Status = QcomBattReadLocked(Battery, Setting->Block, Setting->Register, &Battery->FirmwarePort[Index],
                                    sizeof(UCHAR));
    }
    if (!NT_SUCCESS(Status))
        return;
    Battery->ControlsPort = TRUE;
    for (Index = 0; Index < RTL_NUMBER_OF(QcomBattPortSettings) && NT_SUCCESS(Status); ++Index)
    {
        Setting = &QcomBattPortSettings[Index];
        Status = QcomBattChange(Battery, Setting->Block, Setting->Register, Setting->Mask, Setting->Value);
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcombatt: the USB port only takes power: %lx\n", Status);
        QcomBattReleasePort(Battery);
    }
}

/* The chip keeps its settings while the phone restarts or is off, and the firmware may count on its own */
static
VOID
QcomBattReleaseCharger(
    _In_ PQCOMBATT_EXTENSION Battery)
{
    if (!Battery->ControlsCharging)
        return;
    QcomBattReleasePort(Battery);
    QcomBattSuspendInput(Battery, FALSE);
    QcomBattLimitCharger(Battery, MAXUCHAR, MAXUCHAR);
    QcomBattSwitchCharger(Battery, TRUE);
    Battery->ControlsCharging = FALSE;
}

static
VOID
QcomBattTakeCharger(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    NTSTATUS Status;

    ExAcquireFastMutex(&Battery->Lock);
    Status = QcomBattRead(Battery, BlockCharger, CHARGER_CURRENT, &Battery->FirmwareCurrent, sizeof(UCHAR));
    if (NT_SUCCESS(Status))
        Status = QcomBattRead(Battery, BlockCharger, CHARGER_VOLTAGE, &Battery->FirmwareVoltage, sizeof(UCHAR));
    ExReleaseFastMutex(&Battery->Lock);
    if (!NT_SUCCESS(Status))
    {
        Battery->ControlsCharging = FALSE;
        return;
    }
    Battery->Zone = CHARGE_NO_ZONE;
    Battery->Tier = 0;
    QcomBattTakePort(Battery);
    /* A system that crashed may have left the input off */
    QcomBattSuspendInput(Battery, FALSE);
}

static
ULONG
QcomBattFindZone(
    _In_ PQCOMBATT_EXTENSION Battery,
    _In_ ULONG Temperature)
{
    ULONG Zone, Hysteresis = Battery->Zone == CHARGE_NO_ZONE ? CHARGE_HYSTERESIS : 0;

    if (Temperature < CHARGE_COLDEST + Hysteresis ||
        Temperature + Hysteresis >= QcomBattChargeZones[CHARGE_NO_ZONE - 1].Below)
    {
        return CHARGE_NO_ZONE;
    }
    for (Zone = 0; Temperature >= QcomBattChargeZones[Zone].Below; ++Zone)
        ;
    return Zone;
}

/* Returns whether the battery may charge for now */
static
BOOLEAN
QcomBattDefend(
    _Inout_ PQCOMBATT_EXTENSION Battery,
    _In_ const QCOMBATT_READING *Reading)
{
    ULONGLONG Now = KeQueryInterruptTime(), Seconds;
    ULONG Percent = Reading->Level * 100 / SOC_LEVEL_FULL;

    if (!Reading->Plugged)
    {
        Battery->Defending = FALSE;
        Battery->DefendSince = 0;
        return TRUE;
    }
    Seconds = Battery->DefendSince ? (Now - Battery->DefendSince) / 10000000 : 0;
    if (!Battery->Defending)
    {
        if (Reading->Temperature < DEFEND_TEMPERATURE || Reading->MilliVolts < DEFEND_LEAVE_MILLIVOLTS)
            Battery->DefendSince = 0;
        else if (!Battery->DefendSince && Reading->MilliVolts >= DEFEND_MILLIVOLTS)
            Battery->DefendSince = Now;
        else if (Battery->DefendSince && Seconds >= DEFEND_SECONDS)
        {
            DPRINT1("qcombatt: warm and full for %I64u s, draining to %u%%\n", Seconds, DEFEND_HIGH_PERCENT);
            Battery->Defending = TRUE;
            Battery->DefendSince = Now;
        }
    }
    else if (Reading->Temperature <= DEFEND_END_TEMPERATURE || Percent <= DEFEND_END_PERCENT ||
             (Seconds >= DEFEND_END_LATE_SECONDS && Reading->Temperature <= DEFEND_END_LATE_TEMPERATURE))
    {
        DPRINT1("qcombatt: charging to the full again\n");
        Battery->Defending = FALSE;
        Battery->DefendSince = 0;
    }
    return !Battery->Defending || Percent < DEFEND_LOW_PERCENT;
}

static
VOID
QcomBattControlCharging(
    _Inout_ PQCOMBATT_EXTENSION Battery,
    _In_ const QCOMBATT_READING *Reading)
{
    const QCOMBATT_CHARGE_ZONE *Limits;
    ULONG Zone = QcomBattFindZone(Battery, Reading->Temperature);
    BOOLEAN Allowed = QcomBattDefend(Battery, Reading), Suspend;

    if (Zone != Battery->Zone)
        DPRINT1("qcombatt: %lu tenths of a kelvin, charging zone %lu\n", Reading->Temperature, Zone);
    /* The voltage falls again only with a discharge, so the tier does too */
    if (Zone != Battery->Zone || !Reading->Plugged || Reading->MicroAmps < -QCOMBATT_IDLE_MICROAMPS)
        Battery->Tier = 0;
    Battery->Zone = Zone;

    Suspend = Battery->Supplying ||
              (Battery->Defending && Reading->Level * 100 / SOC_LEVEL_FULL > DEFEND_HIGH_PERCENT);
    if (Suspend != Battery->Suspended)
        QcomBattSuspendInput(Battery, Suspend);

    if (Zone == CHARGE_NO_ZONE || !Allowed)
    {
        QcomBattSwitchCharger(Battery, FALSE);
        return;
    }
    Limits = &QcomBattChargeZones[Zone];
    while (Battery->Tier + 1 < CHARGE_TIERS && Limits->MilliAmps[Battery->Tier + 1] &&
           Reading->MilliVolts + CHARGE_TIER_MARGIN >= QcomBattChargeVoltages[Battery->Tier])
    {
        ++Battery->Tier;
    }
    QcomBattLimitCharger(Battery, (UCHAR)(Limits->MilliAmps[Battery->Tier] / CHARGER_CURRENT_STEP),
                         CHARGER_VOLTAGE_CODE(QcomBattChargeVoltages[Battery->Tier]));
    QcomBattSwitchCharger(Battery, TRUE);
}

/*
 * One low voltage may come from a load for a moment, so it takes several in a row. At the empty voltage the system
 * carries out its policy for a critical battery, which may be to do nothing. The last voltage is where the firmware of
 * a PC cuts the power; this phone has no firmware that would, so the driver does.
 */
static
VOID
QcomBattCheckEmpty(
    _Inout_ PQCOMBATT_EXTENSION Battery,
    _In_ const QCOMBATT_READING *Reading)
{
    BOOLEAN Discharging = (QcomBattPowerState(Reading) & BATTERY_DISCHARGING) != 0, Empty = Battery->Empty;
    NTSTATUS Status;

    Battery->EmptyPoints = Reading->MilliVolts <= EMPTY_MILLIVOLTS || !Reading->Level ? Battery->EmptyPoints + 1 : 0;
    Battery->LastPoints = Reading->MilliVolts <= LAST_MILLIVOLTS ? Battery->LastPoints + 1 : 0;
    if (Discharging && Battery->EmptyPoints >= EMPTY_POINTS)
        Empty = TRUE;
    else if (!Discharging && Reading->Level && Reading->MilliVolts >= EMPTY_LEAVE_MILLIVOLTS)
        Empty = FALSE;
    if (Empty != Battery->Empty)
    {
        DPRINT1("qcombatt: battery %s: %lu mV, level %u of %u\n", Empty ? "empty" : "no longer empty",
                Reading->MilliVolts, Reading->Level, SOC_LEVEL_FULL);
        Battery->Empty = Empty;
        BatteryClassStatusNotify(Battery->ClassData);
    }
    if (Discharging && Battery->LastPoints >= EMPTY_POINTS && !Battery->PoweringOff)
    {
        DPRINT1("qcombatt: %lu mV, turning the phone off\n", Reading->MilliVolts);
        Status = ZwInitiatePowerAction(PowerActionShutdownOff, PowerSystemShutdown, POWER_ACTION_CRITICAL, TRUE);
        if (NT_SUCCESS(Status))
            Battery->PoweringOff = TRUE;
        else
            DPRINT1("qcombatt: the phone stays on: %lx\n", Status);
    }
}

static
VOID
NTAPI
QcomBattWatch(
    _In_ PVOID StartContext)
{
    PQCOMBATT_EXTENSION Battery = StartContext;
    QCOMBATT_READING Reading;
    LARGE_INTEGER Interval;
    NTSTATUS Status;

    if (Battery->ControlsCharging)
        QcomBattTakeCharger(Battery);
    while (!Battery->Stopping)
    {
        if (Battery->ControlsPort)
            QcomBattControlPort(Battery);
        ExAcquireFastMutex(&Battery->Lock);
        Status = QcomBattReadAll(Battery, &Reading);
        ExReleaseFastMutex(&Battery->Lock);
        Interval.QuadPart = -10000000LL * WATCH_SECONDS;
        if (NT_SUCCESS(Status))
        {
            Battery->Failures = 0;
            QcomBattCheckEmpty(Battery, &Reading);
            if (Battery->ControlsCharging)
                QcomBattControlCharging(Battery, &Reading);
            /* Too much current on the port does not interrupt */
            if (Reading.MilliVolts < WATCH_LOW_MILLIVOLTS || Battery->Supplying)
                Interval.QuadPart = -10000000LL * WATCH_LOW_SECONDS;
        }
        else if (++Battery->Failures == WATCH_FAILURES)
        {
            /* Nothing is known about the battery, so it does not charge */
            DPRINT1("qcombatt: the battery cannot be watched: %lx\n", Status);
            if (Battery->ControlsCharging)
                QcomBattSwitchCharger(Battery, FALSE);
        }
        KeWaitForSingleObject(&Battery->Wake, Executive, KernelMode, FALSE, &Interval);
    }
    QcomBattReleaseCharger(Battery);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
NTSTATUS
QcomBattStartWatcher(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    HANDLE Thread;
    NTSTATUS Status;

    ASSERT(!Battery->Watcher);
    Battery->Stopping = FALSE;
    Battery->Empty = FALSE;
    Battery->Defending = FALSE;
    Battery->DefendSince = 0;
    Battery->EmptyPoints = Battery->LastPoints = Battery->Failures = 0;
    Battery->PoweringOff = FALSE;
    KeClearEvent(&Battery->Wake);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, QcomBattWatch, Battery);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ObReferenceObjectByHandle(Thread, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&Battery->Watcher,
                                       NULL);
    ASSERT(NT_SUCCESS(Status));
    ZwClose(Thread);
    return Status;
}

static
VOID
QcomBattStopWatcher(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    if (!Battery->Watcher)
        return;
    Battery->Stopping = TRUE;
    KeSetEvent(&Battery->Wake, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(Battery->Watcher, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Battery->Watcher);
    Battery->Watcher = NULL;
}

static
NTSTATUS
NTAPI
QcomBattQueryTag(
    _In_ PVOID Context,
    _Out_ PULONG BatteryTag)
{
    PQCOMBATT_EXTENSION Battery = Context;
    NTSTATUS Status;

    ExAcquireFastMutex(&Battery->Lock);
    Status = QcomBattCheckPresence(Battery);
    ExReleaseFastMutex(&Battery->Lock);
    *BatteryTag = NT_SUCCESS(Status) ? QCOMBATT_TAG : BATTERY_TAG_INVALID;
    return Status;
}

static
NTSTATUS
NTAPI
QcomBattQueryStatus(
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _Out_ PBATTERY_STATUS BatteryStatus)
{
    PQCOMBATT_EXTENSION Battery = Context;
    QCOMBATT_READING Reading;
    ULONG Drain;
    NTSTATUS Status;

    RtlZeroMemory(BatteryStatus, sizeof(*BatteryStatus));
    if (BatteryTag != QCOMBATT_TAG)
        return STATUS_NO_SUCH_DEVICE;
    ExAcquireFastMutex(&Battery->Lock);
    Status = QcomBattReadAll(Battery, &Reading);
    if (NT_SUCCESS(Status))
    {
        BatteryStatus->PowerState = QcomBattPowerState(&Reading);
        BatteryStatus->Capacity = (ULONG)((ULONG64)Battery->FullCapacity * Reading.Level / SOC_LEVEL_FULL);
        /* The system carries out its policy for a critical battery */
        if (Battery->Empty && (BatteryStatus->PowerState & BATTERY_DISCHARGING))
        {
            BatteryStatus->PowerState |= BATTERY_CRITICAL;
        }
        BatteryStatus->Voltage = Reading.MilliVolts;
        if (BatteryStatus->PowerState & (BATTERY_CHARGING | BATTERY_DISCHARGING))
            BatteryStatus->Rate = (LONG)((LONG64)Reading.MicroAmps * (LONG)Reading.MilliVolts / 1000000);
        if ((BatteryStatus->PowerState & BATTERY_DISCHARGING) && BatteryStatus->Rate < 0)
        {
            Drain = (ULONG)-BatteryStatus->Rate;
            Battery->AverageDrain = Battery->AverageDrain ? (3 * Battery->AverageDrain + Drain) / 4 : Drain;
        }
        else
        {
            Battery->AverageDrain = 0;
        }
    }
    ExReleaseFastMutex(&Battery->Lock);
    /* The class only asks for the battery again after this status; others make the system forget it */
    return NT_SUCCESS(Status) ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}

static
NTSTATUS
QcomBattEstimateTime(
    _In_ PQCOMBATT_EXTENSION Battery,
    _In_ LONG AtRate,
    _Out_ PULONG Seconds)
{
    BATTERY_STATUS Current;
    ULONG Drain;
    NTSTATUS Status = QcomBattQueryStatus(Battery, QCOMBATT_TAG, &Current);

    *Seconds = BATTERY_UNKNOWN_TIME;
    if (!NT_SUCCESS(Status))
        return Status;
    if (AtRate)
        Drain = AtRate < 0 ? 0 - (ULONG)AtRate : 0;
    else
        Drain = Battery->AverageDrain;
    if (Drain)
        *Seconds = (ULONG)min((ULONG64)Current.Capacity * 3600 / Drain, BATTERY_UNKNOWN_TIME - 1);
    return STATUS_SUCCESS;
}

static
NTSTATUS
QcomBattReadTemperature(
    _In_ PQCOMBATT_EXTENSION Battery,
    _Out_ PULONG Temperature)
{
    USHORT Value;
    NTSTATUS Status;

    ExAcquireFastMutex(&Battery->Lock);
    Status = QcomBattRead(Battery, BlockInfo, INFO_TEMPERATURE, &Value, sizeof(Value));
    ExReleaseFastMutex(&Battery->Lock);
    /* From quarters to tenths of a kelvin */
    *Temperature = (ULONG)(Value & INFO_TEMPERATURE_MASK) * 5 / 2;
    return Status;
}

static
NTSTATUS
QcomBattReturn(
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size,
    _Out_writes_bytes_to_(BufferLength, *ReturnedLength) PVOID Buffer,
    _In_ ULONG BufferLength,
    _Out_ PULONG ReturnedLength)
{
    *ReturnedLength = Size;
    if (BufferLength < Size)
        return STATUS_BUFFER_TOO_SMALL;
    RtlCopyMemory(Buffer, Data, Size);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
QcomBattQueryInformation(
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _In_ BATTERY_QUERY_INFORMATION_LEVEL Level,
    _In_ LONG AtRate,
    _Out_writes_bytes_to_(BufferLength, *ReturnedLength) PVOID Buffer,
    _In_ ULONG BufferLength,
    _Out_ PULONG ReturnedLength)
{
    static const WCHAR DeviceName[] = L"Internal Battery";
    static const WCHAR UniqueId[] = L"QualcommPmicBattery";
    PQCOMBATT_EXTENSION Battery = Context;
    BATTERY_INFORMATION Information;
    BATTERY_REPORTING_SCALE Scale;
    ULONG Value;
    NTSTATUS Status;

    *ReturnedLength = 0;
    if (BatteryTag != QCOMBATT_TAG)
        return STATUS_NO_SUCH_DEVICE;
    switch (Level)
    {
        case BatteryInformation:
            RtlZeroMemory(&Information, sizeof(Information));
            Information.Capabilities = BATTERY_SYSTEM_BATTERY;
            Information.Technology = 1;
            RtlCopyMemory(Information.Chemistry, "LION", sizeof(Information.Chemistry));
            Information.DesignedCapacity = Battery->DesignCapacity;
            Information.FullChargedCapacity = Battery->FullCapacity;
            Information.DefaultAlert1 = Battery->FullCapacity * QCOMBATT_ALERT_PERCENT / 100;
            Information.DefaultAlert2 = Battery->FullCapacity * 2 * QCOMBATT_ALERT_PERCENT / 100;
            Information.CycleCount = Battery->Cycles;
            return QcomBattReturn(&Information, sizeof(Information), Buffer, BufferLength, ReturnedLength);

        case BatteryGranularityInformation:
            Scale.Capacity = Battery->FullCapacity;
            Scale.Granularity = max(Battery->FullCapacity / SOC_LEVEL_FULL, 1);
            return QcomBattReturn(&Scale, sizeof(Scale), Buffer, BufferLength, ReturnedLength);

        case BatteryTemperature:
            Status = QcomBattReadTemperature(Battery, &Value);
            break;

        case BatteryEstimatedTime:
            Status = QcomBattEstimateTime(Battery, AtRate, &Value);
            break;

        case BatteryDeviceName:
            return QcomBattReturn(DeviceName, sizeof(DeviceName), Buffer, BufferLength, ReturnedLength);

        case BatteryUniqueID:
            return QcomBattReturn(UniqueId, sizeof(UniqueId), Buffer, BufferLength, ReturnedLength);

        default:
            return STATUS_INVALID_DEVICE_REQUEST;
    }
    return NT_SUCCESS(Status) ? QcomBattReturn(&Value, sizeof(Value), Buffer, BufferLength, ReturnedLength) : Status;
}

static
NTSTATUS
QcomBattComplete(
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
VOID
NTAPI
QcomBattInsertThermal(
    _In_ PIO_CSQ Queue,
    _In_ PIRP Irp)
{
    PQCOMBATT_EXTENSION Battery = CONTAINING_RECORD(Queue, QCOMBATT_EXTENSION, ThermalQueue);

    InsertTailList(&Battery->ThermalList, &Irp->Tail.Overlay.ListEntry);
}

static
VOID
NTAPI
QcomBattRemoveThermal(
    _In_ PIO_CSQ Queue,
    _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Queue);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
}

static
PIRP
NTAPI
QcomBattPeekThermal(
    _In_ PIO_CSQ Queue,
    _In_opt_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PQCOMBATT_EXTENSION Battery = CONTAINING_RECORD(Queue, QCOMBATT_EXTENSION, ThermalQueue);
    PLIST_ENTRY Next = Irp ? Irp->Tail.Overlay.ListEntry.Flink : Battery->ThermalList.Flink;

    UNREFERENCED_PARAMETER(Context);
    return Next == &Battery->ThermalList ? NULL : CONTAINING_RECORD(Next, IRP, Tail.Overlay.ListEntry);
}

static
VOID
NTAPI
QcomBattLockThermal(
    _In_ PIO_CSQ Queue,
    _Out_ PKIRQL Irql)
{
    KeAcquireSpinLock(&CONTAINING_RECORD(Queue, QCOMBATT_EXTENSION, ThermalQueue)->ThermalLock, Irql);
}

static
VOID
NTAPI
QcomBattUnlockThermal(
    _In_ PIO_CSQ Queue,
    _In_ KIRQL Irql)
{
    KeReleaseSpinLock(&CONTAINING_RECORD(Queue, QCOMBATT_EXTENSION, ThermalQueue)->ThermalLock, Irql);
}

static
VOID
NTAPI
QcomBattCancelThermal(
    _In_ PIO_CSQ Queue,
    _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Queue);
    Irp->IoStatus.Information = 0;
    QcomBattComplete(Irp, STATUS_CANCELLED);
}

/* The system reads the temperature every polling period by itself, so a second query waits until the device goes away */
static
NTSTATUS
QcomBattThermalControl(
    _In_ PQCOMBATT_EXTENSION Battery,
    _Inout_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG InputLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    ACPI_THERMAL_INFORMATION_EX Information;
    ULONG Temperature, Length;
    NTSTATUS Status;

    Irp->IoStatus.Information = 0;
    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_THERMAL_SET_COOLING_POLICY:
            return QcomBattComplete(Irp, STATUS_SUCCESS);

        case IOCTL_THERMAL_READ_TEMPERATURE:
            Status = QcomBattReadTemperature(Battery, &Temperature);
            if (NT_SUCCESS(Status))
                Status = QcomBattReturn(&Temperature, sizeof(Temperature), Buffer, OutputLength, &Length);
            if (NT_SUCCESS(Status))
                Irp->IoStatus.Information = Length;
            return QcomBattComplete(Irp, Status);

        default:
            ASSERT(Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_THERMAL_QUERY_INFORMATION);
            break;
    }

    if (OutputLength < sizeof(Information))
        return QcomBattComplete(Irp, STATUS_BUFFER_TOO_SMALL);
    if (InputLength >= sizeof(ULONG) && *(PULONG)Buffer)
    {
        IoCsqInsertIrp(&Battery->ThermalQueue, Irp, NULL);
        return STATUS_PENDING;
    }
    RtlZeroMemory(&Information, sizeof(Information));
    Information.ThermalStamp = 1;
    Information.PassiveTripPoint = Information.ThermalStandbyTripPoint = Information.S4TransitionTripPoint = MAXULONG;
    Information.CriticalTripPoint = HOT_SHUTDOWN;
    Information.PollingPeriod = WATCH_SECONDS * 1000;
    Status = QcomBattReadTemperature(Battery, &Information.CurrentTemperature);
    if (NT_SUCCESS(Status))
        Status = QcomBattReturn(&Information, sizeof(Information), Buffer, OutputLength, &Length);
    if (NT_SUCCESS(Status))
        Irp->IoStatus.Information = Length;
    return QcomBattComplete(Irp, Status);
}

static
NTSTATUS
QcomBattStartThermal(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    NTSTATUS Status = IoRegisterDeviceInterface(Battery->Pdo, &GUID_DEVICE_THERMAL_ZONE, NULL, &Battery->ThermalInterface);

    if (NT_SUCCESS(Status))
        Status = IoSetDeviceInterfaceState(&Battery->ThermalInterface, TRUE);
    return Status;
}

static
VOID
QcomBattStopThermal(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    PIRP Irp;

    if (Battery->ThermalInterface.Buffer)
    {
        (VOID)IoSetDeviceInterfaceState(&Battery->ThermalInterface, FALSE);
        RtlFreeUnicodeString(&Battery->ThermalInterface);
        RtlZeroMemory(&Battery->ThermalInterface, sizeof(Battery->ThermalInterface));
    }
    while ((Irp = IoCsqRemoveNextIrp(&Battery->ThermalQueue, NULL)) != NULL)
    {
        Irp->IoStatus.Information = 0;
        QcomBattComplete(Irp, STATUS_DEVICE_REMOVED);
    }
}

/* The class polls after this answer, which catches what has no interrupt; the interrupts notify it all the same */
static
NTSTATUS
NTAPI
QcomBattSetStatusNotify(
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _In_ PBATTERY_NOTIFY BatteryNotify)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BatteryTag);
    UNREFERENCED_PARAMETER(BatteryNotify);
    return STATUS_NOT_SUPPORTED;
}

static
NTSTATUS
NTAPI
QcomBattDisableStatusNotify(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    return STATUS_SUCCESS;
}

/* TODO: requests to stop or force charging */
static
NTSTATUS
NTAPI
QcomBattSetInformation(
    _In_ PVOID Context,
    _In_ ULONG BatteryTag,
    _In_ BATTERY_SET_INFORMATION_LEVEL Level,
    _In_opt_ PVOID Buffer)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BatteryTag);
    UNREFERENCED_PARAMETER(Level);
    UNREFERENCED_PARAMETER(Buffer);
    return STATUS_NOT_SUPPORTED;
}

static
BOOLEAN
NTAPI
QcomBattInterrupt(
    _In_ PKINTERRUPT Interrupt,
    _In_ PVOID ServiceContext)
{
    PQCOMBATT_EXTENSION Battery = ServiceContext;
    BOOLEAN Ours = FALSE;
    ULONG Index;

    UNREFERENCED_PARAMETER(Interrupt);

    for (Index = 0; Index < QCOMBATT_INTERRUPT_BLOCKS; ++Index)
        Ours |= QcomSpmiTakeInterrupt(&Battery->Blocks[Index]);
    if (Ours)
        KeInsertQueueDpc(&Battery->Dpc, NULL, NULL);
    return Ours;
}

static
VOID
NTAPI
QcomBattDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PQCOMBATT_EXTENSION Battery = DeferredContext;
    ULONG Index;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    KeAcquireSpinLockAtDpcLevel(&Battery->InterruptLock);
    for (Index = 0; Index < QCOMBATT_INTERRUPT_BLOCKS && Battery->Listening; ++Index)
    {
        Status = QcomSpmiRearmInterrupt(&Battery->Blocks[Index], QcomBattRising[Index] | QcomBattFalling[Index]);
        if (!NT_SUCCESS(Status))
            DPRINT1("qcombatt: block %lx no longer interrupts: %lx\n", Battery->Blocks[Index].Number, Status);
    }
    KeReleaseSpinLockFromDpcLevel(&Battery->InterruptLock);
    KeSetEvent(&Battery->Wake, IO_NO_INCREMENT, FALSE);
    BatteryClassStatusNotify(Battery->ClassData);
}

static
NTSTATUS
QcomBattEnableInterrupts(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    PQCOM_SPMI_BLOCK Block;
    UCHAR Bits;
    ULONG Index;
    KIRQL OldIrql;
    NTSTATUS Status = STATUS_SUCCESS;

    KeAcquireSpinLock(&Battery->InterruptLock, &OldIrql);
    Battery->Listening = TRUE;
    for (Index = 0; Index < QCOMBATT_INTERRUPT_BLOCKS && NT_SUCCESS(Status); ++Index)
    {
        Block = &Battery->Blocks[Index];
        Bits = QcomBattRising[Index] | QcomBattFalling[Index];
        /* The chip keeps what an earlier system enabled */
        Status = QcomSpmiWrite(Block, QCOM_BLOCK_ENABLE_CLEAR, MAXUCHAR);
        if (NT_SUCCESS(Status))
            Status = QcomSpmiSetBits(Block, QCOM_BLOCK_INTERRUPT_EDGE, Bits);
        if (NT_SUCCESS(Status))
            Status = QcomSpmiSetBits(Block, QCOM_BLOCK_INTERRUPT_RISING, QcomBattRising[Index]);
        if (NT_SUCCESS(Status) && QcomBattFalling[Index])
            Status = QcomSpmiSetBits(Block, QCOM_BLOCK_INTERRUPT_FALLING, QcomBattFalling[Index]);
        if (NT_SUCCESS(Status))
            Status = QcomSpmiWrite(Block, QCOM_BLOCK_LATCHED_CLEAR, MAXUCHAR);
        if (NT_SUCCESS(Status))
        {
            QcomSpmiEnableInterrupt(Block);
            Status = QcomSpmiWrite(Block, QCOM_BLOCK_ENABLE_SET, Bits);
        }
    }
    KeReleaseSpinLock(&Battery->InterruptLock, OldIrql);
    return Status;
}

static
VOID
QcomBattDisableInterrupts(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    PQCOM_SPMI_BLOCK Block;
    ULONG Index;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Battery->InterruptLock, &OldIrql);
    Battery->Listening = FALSE;
    for (Index = 0; Index < QCOMBATT_INTERRUPT_BLOCKS; ++Index)
    {
        Block = &Battery->Blocks[Index];
        if (!NT_SUCCESS(QcomSpmiWrite(Block, QCOM_BLOCK_ENABLE_CLEAR, MAXUCHAR)))
            DPRINT1("qcombatt: block %lx not disabled\n", Block->Number);
        QcomSpmiDisableInterrupt(Block);
    }
    KeReleaseSpinLock(&Battery->InterruptLock, OldIrql);
}

static
NTSTATUS
QcomBattConnect(
    _Inout_ PQCOMBATT_EXTENSION Battery,
    _In_opt_ PCM_RESOURCE_LIST Resources)
{
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor;
    ULONG Index;

    ASSERT(!Battery->Interrupt);
    if (!Resources || !Resources->Count)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (Index = 0; Index < Resources->List[0].PartialResourceList.Count; ++Index)
    {
        Descriptor = &Resources->List[0].PartialResourceList.PartialDescriptors[Index];
        if (Descriptor->Type != CmResourceTypeInterrupt)
            continue;
        return IoConnectInterrupt(&Battery->Interrupt, QcomBattInterrupt, Battery, NULL,
                                  Descriptor->u.Interrupt.Vector,
                                  (KIRQL)Descriptor->u.Interrupt.Level,
                                  (KIRQL)Descriptor->u.Interrupt.Level,
                                  (Descriptor->Flags & CM_RESOURCE_INTERRUPT_LATCHED) ? Latched : LevelSensitive,
                                  Descriptor->ShareDisposition == CmResourceShareShared,
                                  Descriptor->u.Interrupt.Affinity, FALSE);
    }
    return STATUS_DEVICE_CONFIGURATION_ERROR;
}

static
VOID
QcomBattDescribe(
    _Inout_ PQCOMBATT_EXTENSION Battery,
    _In_ PFDT_DRIVER_TREE Tree)
{
    ULONG Phandle, Node = FDT_NO_NODE, Lowest, Highest, MicroampHours, Length;
    const VOID *Compatible;

    /* The charge limits are those of one battery. TODO: limits for other phones */
    Compatible = FdtGetProperty(&Tree->Fdt, FdtRootNode(&Tree->Fdt), "compatible", &Length);
    Battery->ControlsCharging = Compatible && FdtStringListContains(Compatible, Length, "google,sargo");
    if (FdtReadU32(&Tree->Fdt, Tree->Node, "monitored-battery", &Phandle))
        Node = FdtDriverFindPhandle(Tree, Phandle);
    Battery->NominalMilliVolts = DEFAULT_MILLIVOLTS;
    if (Node != FDT_NO_NODE && FdtReadU32(&Tree->Fdt, Node, "voltage-min-design-microvolt", &Lowest) &&
        FdtReadU32(&Tree->Fdt, Node, "voltage-max-design-microvolt", &Highest) && Lowest && Lowest <= Highest)
    {
        Battery->NominalMilliVolts = (Lowest / 1000 + Highest / 1000) / 2;
    }
    Battery->DesignCapacity = BATTERY_UNKNOWN_CAPACITY;
    if (Node != FDT_NO_NODE && FdtReadU32(&Tree->Fdt, Node, "charge-full-design-microamp-hours", &MicroampHours) &&
        MicroampHours >= 1000)
    {
        Battery->DesignCapacity = QcomBattMilliwattHours(Battery, MicroampHours / 1000);
    }
    Battery->FullCapacity = Battery->DesignCapacity;
}

static
NTSTATUS
QcomBattMap(
    _Inout_ PQCOMBATT_EXTENSION Battery,
    _In_ PFDT_DRIVER_TREE Tree)
{
    QCOM_SPMI_ARBITER Arbiter;
    ULONG Chip, Bus = FDT_NO_NODE, Length, Index;
    const VOID *Number = NULL;
    NTSTATUS Status;

    Chip = FdtDriverFindParentNode(Tree, Tree->Node);
    if (Chip != FDT_NO_NODE)
    {
        Bus = FdtDriverFindParentNode(Tree, Chip);
        Number = FdtGetProperty(&Tree->Fdt, Chip, "reg", &Length);
    }
    if (Bus == FDT_NO_NODE || !Number || Length < sizeof(ULONG) || FdtReadBigEndian32(Number) > 0xF)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Status = QcomSpmiOpen(Tree, Bus, &Arbiter);
    for (Index = 0; Index < BlockCount && NT_SUCCESS(Status); ++Index)
    {
        Status = QcomSpmiMapBlock(&Arbiter, QCOM_SPMI_BLOCK_NUMBER(FdtReadBigEndian32(Number), QcomBattAddresses[Index]),
                                  &Battery->Blocks[Index]);
    }
    QcomSpmiClose(&Arbiter);
    return Status;
}

static
VOID
QcomBattStop(
    _Inout_ PQCOMBATT_EXTENSION Battery)
{
    ULONG Index;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    QcomBattStopThermal(Battery);
    QcomBattStopWatcher(Battery);
    if (Battery->Interrupt)
    {
        /* Other drivers share the interrupt, so the chip has to be quiet before nobody answers for it here */
        QcomBattDisableInterrupts(Battery);
        IoDisconnectInterrupt(Battery->Interrupt);
        Battery->Interrupt = NULL;
        KeFlushQueuedDpcs();
    }
    if (Battery->ClassData)
    {
        IoWMIRegistrationControl(Battery->Self, WMIREG_ACTION_DEREGISTER);
        BatteryClassUnload(Battery->ClassData);
        Battery->ClassData = NULL;
    }
    for (Index = 0; Index < BlockCount; ++Index)
        QcomSpmiUnmapBlock(&Battery->Blocks[Index]);
}

static
NTSTATUS
QcomBattStart(
    _Inout_ PQCOMBATT_EXTENSION Battery,
    _In_opt_ PCM_RESOURCE_LIST Resources)
{
    BATTERY_MINIPORT_INFO Miniport;
    FDT_DRIVER_TREE Tree;
    NTSTATUS Status;

    ASSERT(!Battery->ClassData);
    Status = FdtDriverOpen(Battery->Pdo, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    QcomBattDescribe(Battery, &Tree);
    Status = QcomBattMap(Battery, &Tree);
    FdtDriverClose(&Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    QcomBattReadHistory(Battery);
    if (Battery->FullCapacity == BATTERY_UNKNOWN_CAPACITY)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    RtlZeroMemory(&Miniport, sizeof(Miniport));
    Miniport.MajorVersion = BATTERY_CLASS_MAJOR_VERSION;
    Miniport.MinorVersion = BATTERY_CLASS_MINOR_VERSION;
    Miniport.Context = Battery;
    Miniport.QueryTag = QcomBattQueryTag;
    Miniport.QueryInformation = QcomBattQueryInformation;
    Miniport.SetInformation = QcomBattSetInformation;
    Miniport.QueryStatus = QcomBattQueryStatus;
    Miniport.SetStatusNotify = QcomBattSetStatusNotify;
    Miniport.DisableStatusNotify = QcomBattDisableStatusNotify;
    Miniport.Pdo = Battery->Pdo;
    Status = BatteryClassInitializeDevice(&Miniport, &Battery->ClassData);
    if (!NT_SUCCESS(Status))
        return Status;
    IoWMIRegistrationControl(Battery->Self, WMIREG_ACTION_REGISTER);

    /* The battery is not used without its protection */
    Status = QcomBattStartWatcher(Battery);
    if (NT_SUCCESS(Status))
        Status = QcomBattStartThermal(Battery);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Without interrupts the class still polls */
    Status = QcomBattConnect(Battery, Resources);
    if (NT_SUCCESS(Status))
        Status = QcomBattEnableInterrupts(Battery);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcombatt: no interrupts: %lx\n", Status);
    DPRINT1("qcombatt: ready, %lu of %lu mWh, %lu cycles\n", Battery->FullCapacity, Battery->DesignCapacity,
            Battery->Cycles);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
QcomBattQueryWmiRegInfo(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Out_ PULONG RegFlags,
    _Out_ PUNICODE_STRING InstanceName,
    _Outptr_ PUNICODE_STRING *RegistryPath,
    _Out_ PUNICODE_STRING MofResourceName,
    _Outptr_ PDEVICE_OBJECT *Pdo)
{
    PQCOMBATT_EXTENSION Battery = DeviceObject->DeviceExtension;

    UNREFERENCED_PARAMETER(InstanceName);
    UNREFERENCED_PARAMETER(MofResourceName);
    *RegFlags = WMIREG_FLAG_INSTANCE_PDO;
    *RegistryPath = &QcomBattRegistryPath;
    *Pdo = Battery->Pdo;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
QcomBattQueryWmiDataBlock(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp,
    _In_ ULONG GuidIndex,
    _In_ ULONG InstanceIndex,
    _In_ ULONG InstanceCount,
    _Out_writes_opt_(InstanceCount) PULONG InstanceLengthArray,
    _In_ ULONG BufferAvail,
    _Out_writes_bytes_opt_(BufferAvail) PUCHAR Buffer)
{
    PQCOMBATT_EXTENSION Battery = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(InstanceIndex);
    UNREFERENCED_PARAMETER(InstanceCount);
    Status = BatteryClassQueryWmiDataBlock(Battery->ClassData, DeviceObject, Irp, GuidIndex, InstanceLengthArray,
                                           BufferAvail, Buffer);
    /* The class leaves the request to its caller only in this case */
    if (Status == STATUS_WMI_GUID_NOT_FOUND)
        Status = WmiCompleteRequest(DeviceObject, Irp, Status, 0, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
QcomBattForward(
    _In_ PQCOMBATT_EXTENSION Battery,
    _Inout_ PIRP Irp)
{
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Battery->Lower, Irp);
}

static
NTSTATUS
NTAPI
QcomBattSystemControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCOMBATT_EXTENSION Battery = DeviceObject->DeviceExtension;
    SYSCTL_IRP_DISPOSITION Disposition = IrpForward;
    NTSTATUS Status = IoAcquireRemoveLock(&Battery->RemoveLock, Irp);

    if (!NT_SUCCESS(Status))
        return QcomBattComplete(Irp, Status);
    if (Battery->ClassData)
        Status = BatteryClassSystemControl(Battery->ClassData, &Battery->Wmi, DeviceObject, Irp, &Disposition);
    if (Disposition == IrpNotCompleted)
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    else if (Disposition == IrpForward)
        Status = QcomBattForward(Battery, Irp);
    IoReleaseRemoveLock(&Battery->RemoveLock, Irp);
    return Status;
}

static
NTSTATUS
NTAPI
QcomBattDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCOMBATT_EXTENSION Battery = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = IoAcquireRemoveLock(&Battery->RemoveLock, Irp);

    if (!NT_SUCCESS(Status))
        return QcomBattComplete(Irp, Status);
    Status = STATUS_NOT_SUPPORTED;
    if (Battery->ClassData)
    {
        switch (Stack->Parameters.DeviceIoControl.IoControlCode)
        {
            case IOCTL_THERMAL_QUERY_INFORMATION:
            case IOCTL_THERMAL_READ_TEMPERATURE:
            case IOCTL_THERMAL_SET_COOLING_POLICY:
                Status = QcomBattThermalControl(Battery, Irp, Stack);
                IoReleaseRemoveLock(&Battery->RemoveLock, Irp);
                return Status;
        }
        Status = BatteryClassIoctl(Battery->ClassData, Irp);
    }
    if (Status == STATUS_NOT_SUPPORTED)
        Status = QcomBattForward(Battery, Irp);
    IoReleaseRemoveLock(&Battery->RemoveLock, Irp);
    return Status;
}

static
NTSTATUS
NTAPI
QcomBattPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCOMBATT_EXTENSION Battery = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_OBJECT Lower = Battery->Lower;
    NTSTATUS Status = IoAcquireRemoveLock(&Battery->RemoveLock, Irp);

    if (!NT_SUCCESS(Status))
        return QcomBattComplete(Irp, Status);
    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = IoForwardIrpSynchronously(Lower, Irp) ? Irp->IoStatus.Status : STATUS_UNSUCCESSFUL;
            if (NT_SUCCESS(Status))
            {
                Status = QcomBattStart(Battery, Stack->Parameters.StartDevice.AllocatedResourcesTranslated);
                if (!NT_SUCCESS(Status))
                {
                    DPRINT1("qcombatt: start failed: %lx\n", Status);
                    QcomBattStop(Battery);
                }
            }
            IoReleaseRemoveLock(&Battery->RemoveLock, Irp);
            return QcomBattComplete(Irp, Status);

        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            QcomBattStop(Battery);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            IoReleaseRemoveLockAndWait(&Battery->RemoveLock, Irp);
            QcomBattStop(Battery);
            IoUnregisterShutdownNotification(DeviceObject);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            Status = QcomBattForward(Battery, Irp);
            IoDetachDevice(Lower);
            IoDeleteDevice(DeviceObject);
            return Status;

        default:
            break;
    }
    Status = QcomBattForward(Battery, Irp);
    IoReleaseRemoveLock(&Battery->RemoveLock, Irp);
    return Status;
}

static
NTSTATUS
NTAPI
QcomBattPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCOMBATT_EXTENSION Battery = DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Battery->Lower, Irp);
}

static
NTSTATUS
NTAPI
QcomBattCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Information = 0;
    return QcomBattComplete(Irp, STATUS_SUCCESS);
}

static
NTSTATUS
NTAPI
QcomBattAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PQCOMBATT_EXTENSION Battery;
    PDEVICE_OBJECT DeviceObject;
    NTSTATUS Status;

    Status = IoCreateDevice(DriverObject, sizeof(*Battery), NULL, FILE_DEVICE_BATTERY, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Battery = DeviceObject->DeviceExtension;
    RtlZeroMemory(Battery, sizeof(*Battery));
    Battery->Self = DeviceObject;
    Battery->Pdo = PhysicalDeviceObject;
    IoInitializeRemoveLock(&Battery->RemoveLock, 'ttBQ', 0, 0);
    KeInitializeSpinLock(&Battery->InterruptLock);
    KeInitializeEvent(&Battery->Wake, SynchronizationEvent, FALSE);
    KeInitializeSpinLock(&Battery->ThermalLock);
    InitializeListHead(&Battery->ThermalList);
    IoCsqInitialize(&Battery->ThermalQueue, QcomBattInsertThermal, QcomBattRemoveThermal, QcomBattPeekThermal,
                    QcomBattLockThermal, QcomBattUnlockThermal, QcomBattCancelThermal);
    ExInitializeFastMutex(&Battery->Lock);
    KeInitializeDpc(&Battery->Dpc, QcomBattDpc, Battery);
    Battery->Wmi.QueryWmiRegInfo = QcomBattQueryWmiRegInfo;
    Battery->Wmi.QueryWmiDataBlock = QcomBattQueryWmiDataBlock;

    Battery->Lower = IoAttachDeviceToDeviceStack(DeviceObject, PhysicalDeviceObject);
    if (!Battery->Lower)
    {
        IoDeleteDevice(DeviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }
    Status = IoRegisterShutdownNotification(DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        IoDetachDevice(Battery->Lower);
        IoDeleteDevice(DeviceObject);
        return Status;
    }
    DeviceObject->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

/* The firmware gets its charger back, and the kernel no longer needs the battery's state */
static
NTSTATUS
NTAPI
QcomBattShutdown(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    QcomBattStopWatcher(DeviceObject->DeviceExtension);
    return QcomBattComplete(Irp, STATUS_SUCCESS);
}

static
VOID
NTAPI
QcomBattUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    RtlFreeUnicodeString(&QcomBattRegistryPath);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS Status = RtlDuplicateUnicodeString(RTL_DUPLICATE_UNICODE_STRING_NULL_TERMINATE, RegistryPath,
                                                &QcomBattRegistryPath);

    if (!NT_SUCCESS(Status))
        return Status;
    DriverObject->DriverExtension->AddDevice = QcomBattAddDevice;
    DriverObject->DriverUnload = QcomBattUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = QcomBattCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = QcomBattCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = QcomBattCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = QcomBattDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = QcomBattPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = QcomBattPower;
    DriverObject->MajorFunction[IRP_MJ_SHUTDOWN] = QcomBattShutdown;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = QcomBattSystemControl;
    return STATUS_SUCCESS;
}
