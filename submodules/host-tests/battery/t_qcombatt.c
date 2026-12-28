/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Qualcomm battery driver against a model of the SPMI arbiter, the fuel gauge and the charger
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntverp.h>
#include <ntifs.h>

static ULONG ModelRead(volatile ULONG *Register);
static VOID ModelWrite(volatile ULONG *Register, ULONG Value);
#define READ_REGISTER_ULONG(r) ModelRead(r)
#define WRITE_REGISTER_ULONG(r, v) ModelWrite(r, v)
#include "sdk/lib/drivers/qcomspmi/qcomspmi.c"
#undef NDEBUG
#include "drivers/battery/qcombatt/qcombatt.c"
#include <hostrt.h>
#include <ucontext.h>

#define CORE    0xc440000
#define CHANNELS 0xc600000
#define OBSERVER 0xe600000
#define CONFIG  0xc40a000
#define FIRST_CHANNEL 13

typedef struct _MODEL_BLOCK
{
    UCHAR Register[256];
    ULONG Accumulate, Status, WriteData, ReadData, WriteStatus, ReadStatus;
} MODEL_BLOCK;

/* In the order of the driver's blocks, on channels from FIRST_CHANNEL */
static MODEL_BLOCK Model[BlockCount];
static ULONG Sram[128];
static ULONG Version, Owner[ARB_MAX_CHANNELS], Map[ARB_MAX_CHANNELS];
static ULONG Mappings, InInterrupt, Interrupts, Torn, BeatChanges, WordReads, PlugAt, Accesses;
static BOOLEAN OtherPhone;
/* The 5 V converter: the lowest limit code at which it starts, and how often it was on */
static ULONG BoostNeeds, BoostStarts;
static BOOLEAN BoostStuck;
static ULONG PowerOffs, ShutdownNotices, InterfaceOn;
/* Commands that end with this status and do nothing */
static ULONG Lost, LostStatus, Commands;
static BOOLEAN Dead, NoBatteryNode, FailConnect, FailClass, NeverReady;
static struct { PUCHAR Va; ULONG64 Base; SIZE_T Size; } Mapped[32];

static PKSERVICE_ROUTINE Routine;
static PVOID RoutineContext;
static BATTERY_MINIPORT_INFO Class;
static ULONG Notified, Registered;

static DRIVER_OBJECT Driver;
static DRIVER_EXTENSION DriverExtension;
static PDEVICE_OBJECT Pdo, Fdo;
static PQCOMBATT_EXTENSION Ext;

static UCHAR Blob[4096];
static ULONG BlobLength;
static CHAR Strings[512];
static ULONG StringsLength;

/* The driver's thread runs in turns with the test, up to its next wait */
static ucontext_t TestTurn, WatcherTurn;
static UCHAR WatcherStack[1 << 18];
static PKSTART_ROUTINE WatcherRoutine;
static PVOID WatcherContext;
static BOOLEAN WatcherLives, InWatcher;
static LONGLONG WatcherWait;

static VOID WatcherMain(VOID)
{
    WatcherRoutine(WatcherContext);
    HostFail("the thread returned");
}

static VOID RunWatcher(VOID)
{
    HOST_CHECK(WatcherLives && !InWatcher);
    InWatcher = TRUE;
    swapcontext(&TestTurn, &WatcherTurn);
    InWatcher = FALSE;
}

NTSTATUS NTAPI PsCreateSystemThread(PHANDLE Thread, ULONG Access, POBJECT_ATTRIBUTES Attributes, HANDLE Process, PCLIENT_ID Client, PKSTART_ROUTINE Start, PVOID Context)
{
    (void)Access; (void)Attributes; (void)Process; (void)Client;
    HOST_CHECK(!WatcherLives);
    WatcherRoutine = Start;
    WatcherContext = Context;
    getcontext(&WatcherTurn);
    WatcherTurn.uc_stack.ss_sp = WatcherStack;
    WatcherTurn.uc_stack.ss_size = sizeof(WatcherStack);
    makecontext(&WatcherTurn, WatcherMain, 0);
    WatcherLives = TRUE;
    *Thread = (HANDLE)2;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsTerminateSystemThread(NTSTATUS Status)
{
    (void)Status;
    HOST_CHECK(InWatcher);
    WatcherLives = FALSE;
    swapcontext(&WatcherTurn, &TestTurn);
    HostFail("a thread that ended runs");
}

static UCHAR ThreadObject;
static POBJECT_TYPE ThreadType;
POBJECT_TYPE *PsThreadType = &ThreadType;
NTSTATUS NTAPI ObReferenceObjectByHandle(HANDLE Handle, ACCESS_MASK Access, POBJECT_TYPE Type, KPROCESSOR_MODE Mode, PVOID *Object, POBJECT_HANDLE_INFORMATION Information)
{
    (void)Access; (void)Type; (void)Mode; (void)Information;
    HOST_CHECK(Handle == (HANDLE)2);
    *Object = &ThreadObject;
    RunWatcher();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ZwClose(HANDLE Handle)
{
    HOST_CHECK(Handle == (HANDLE)2);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI KeWaitForSingleObject(PVOID Object, KWAIT_REASON Reason, KPROCESSOR_MODE Mode, BOOLEAN Alertable, PLARGE_INTEGER Timeout)
{
    (void)Reason; (void)Mode; (void)Alertable;
    if (Object == &ThreadObject)
    {
        HOST_CHECK(Ext->Wake.Header.SignalState);
        while (WatcherLives)
            RunWatcher();
        return STATUS_SUCCESS;
    }
    if (Object == &Ext->Wake)
    {
        HOST_CHECK(InWatcher && Timeout->QuadPart < 0);
        WatcherWait = -Timeout->QuadPart / 10000000;
        swapcontext(&WatcherTurn, &TestTurn);
        Ext->Wake.Header.SignalState = 0;
        return STATUS_SUCCESS;
    }
    if (!((PKEVENT)Object)->Header.SignalState)
        HostFail("a wait that never ends");
    return STATUS_SUCCESS;
}

/* Lets the thread run at each end of its wait */
static VOID Pass(ULONG Seconds)
{
    ULONG64 End = HostGetInterruptTime() + Seconds * 10000000ull;

    while (HostGetInterruptTime() < End)
    {
        HostSetInterruptTime(HostGetInterruptTime() + WatcherWait * 10000000ull);
        RunWatcher();
    }
}

NTSTATUS NTAPI ZwInitiatePowerAction(POWER_ACTION Action, SYSTEM_POWER_STATE State, ULONG Flags, BOOLEAN Asynchronous)
{
    HOST_CHECK(Action == PowerActionShutdownOff && State == PowerSystemShutdown && Flags == POWER_ACTION_CRITICAL && Asynchronous);
    PowerOffs++;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoRegisterShutdownNotification(PDEVICE_OBJECT Device)
{
    (void)Device;
    ShutdownNotices++;
    return STATUS_SUCCESS;
}

VOID NTAPI IoUnregisterShutdownNotification(PDEVICE_OBJECT Device)
{
    (void)Device;
    ShutdownNotices--;
}

NTSTATUS NTAPI IoRegisterDeviceInterface(PDEVICE_OBJECT Device, CONST GUID *Interface, PUNICODE_STRING Reference, PUNICODE_STRING Link)
{
    HOST_CHECK(Device == Pdo && IsEqualGUID(Interface, &GUID_DEVICE_THERMAL_ZONE) && !Reference);
    Link->Length = Link->MaximumLength = 8;
    Link->Buffer = ExAllocatePoolWithTag(PagedPool, 8, 'tseT');
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoSetDeviceInterfaceState(PUNICODE_STRING Link, BOOLEAN Enable)
{
    HOST_CHECK(Link->Length == 8 && InterfaceOn == !Enable);
    InterfaceOn = Enable;
    return STATUS_SUCCESS;
}

static VOID Interrupt(VOID)
{
    ULONG Index, Loops;

    if (InInterrupt)
        return;
    InInterrupt = 1;
    for (Loops = 0; ; ++Loops)
    {
        for (Index = 0; Index < BlockCount && !(Model[Index].Accumulate && Model[Index].Status); ++Index)
            ;
        if (Index == BlockCount)
            break;
        if (!Routine)
            HostFail("block %u interrupts while nobody is connected", Index);
        if (Loops == 8)
            HostFail("the interrupt line stays active");
        Interrupts++;
        if (!Routine((PKINTERRUPT)1, RoutineContext))
            HostFail("an interrupt was not claimed");
    }
    InInterrupt = 0;
}

static VOID SetBit(ULONG Number, UCHAR Bit, BOOLEAN High)
{
    MODEL_BLOCK *Block = &Model[Number];

    if (!(Block->Register[0x10] & Bit) == !High)
        return;
    Block->Register[0x10] ^= Bit;
    if ((Block->Register[0x11] & Bit) && (Block->Register[High ? 0x12 : 0x13] & Bit) &&
        (Block->Register[0x15] & Bit) && !(Block->Register[0x18] & Bit))
    {
        Block->Register[0x18] |= Bit;
        if (Block->Accumulate)
            Block->Status |= Bit;
    }
    Interrupt();
}

static VOID Plug(BOOLEAN In)
{
    Model[BlockMisc].Register[0x0B] = In ? 0x95 : 0x04;
    Model[BlockCharger].Register[0x06] = In ? 0x43 : 0x47;
    SetBit(BlockUsb, 0x10, In);
}

static VOID Access(VOID)
{
    if (++Accesses == PlugAt)
        Plug(!(Model[BlockUsb].Register[0x10] & 0x10));
}

static ULONG64 Physical(volatile ULONG *Register)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Mapped); ++Index)
        if (Mapped[Index].Va && (PUCHAR)Register >= Mapped[Index].Va &&
            (PUCHAR)Register + 4 <= Mapped[Index].Va + Mapped[Index].Size)
            return Mapped[Index].Base + ((PUCHAR)Register - Mapped[Index].Va);
    HostFail("access outside the mapped registers");
}

static MODEL_BLOCK *Channel(ULONG64 Number)
{
    if (Number < FIRST_CHANNEL || Number >= FIRST_CHANNEL + BlockCount)
        HostFail("access to channel %u of another processor", (ULONG)Number);
    return &Model[Number - FIRST_CHANNEL];
}

static ULONG ModelRead(volatile ULONG *Register)
{
    ULONG64 Address = Physical(Register);
    MODEL_BLOCK *Block;
    ULONG Value;

    if (Address == CORE)
        return Version;
    if (Address == CORE + 4)
        return 0x80200200;
    if (Address >= CORE + 0x900 && Address < CORE + 0x1100)
        return Map[(Address - CORE - 0x900) / 4];
    if (Address >= CONFIG + 0x700 && Address < CONFIG + 0xF00)
        return Owner[(Address - CONFIG - 0x700) / 4];
    if (Address >= OBSERVER)
    {
        Block = Channel((Address - OBSERVER) / 0x80);
        Value = (Address & 0x7F) == 0x08 ? Block->ReadStatus : Block->ReadData;
    }
    else
    {
        Block = Channel((Address - CHANNELS) / 0x10000);
        switch (Address & 0xFFFF)
        {
            case 0x008: Value = Block->WriteStatus; break;
            case 0x104: Value = Block->Status; break;
            default: HostFail("read of channel register %x", (ULONG)(Address & 0xFFFF));
        }
    }
    if (!InInterrupt)
        Access();
    return Value;
}

static VOID ChipRead(MODEL_BLOCK *Block, UCHAR Register, ULONG Length)
{
    UCHAR *Memory = Model[BlockMemory].Register;

    HOST_CHECK(Register + Length <= 256);
    if (Block == &Model[BlockLevel] && Register == 0x09 && Torn)
    {
        Torn--;
        Block->ReadData = 0x8180;
        return;
    }
    if (Block == &Model[BlockMemory])
    {
        if (Register == 0x67)
        {
            if (Memory[0x50] != 0xA0 || Memory[0x51] || Memory[0x62] || Length != 4)
                HostFail("the gauge's memory is read without a request");
            WordReads++;
            memcpy(Memory + 0x67, &Sram[Memory[0x61]], 4);
            if (BeatChanges)
            {
                BeatChanges--;
                Memory[0x67] ^= 0xFF;
                Memory[0x57] = (Memory[0x57] + 1) & 0xF;
            }
        }
        Memory[0x54] = (Memory[0x50] & 0x80) && !NeverReady ? 2 : 0;
    }
    Block->ReadData = 0;
    memcpy(&Block->ReadData, Block->Register + Register, Length);
}

/* What is on the port: nothing, the PC, or a device that takes power */
typedef enum { PortEmpty, PortPc, PortDock, PortDebug, PortAudio, PortDockCable } PORT;
static PORT OnPort;

static VOID UpdatePort(BOOLEAN Interrupts)
{
    static const UCHAR Consumer[] = { 0, 0, 0x08, 0x02, 0x01, 0x04 };
    UCHAR *Usb = Model[BlockUsb].Register, Role = Usb[0x68] & 7;
    UCHAR Old[4];
    BOOLEAN Supply = OnPort > PortPc && !(Role & 5);

    memcpy(Old, Usb + 0x0B, 4);
    Usb[0x0B] = OnPort == PortPc ? 0x80 : 0;
    Usb[0x0C] = Supply ? Consumer[OnPort] : 0;
    Usb[0x0E] = OnPort == PortPc ? 0x53 : Supply ? 0x91 : 0;
    if (Interrupts && memcmp(Old, Usb + 0x0B, 4) && (Usb[0x67] & 4))
    {
        SetBit(BlockUsb, 0x80, TRUE);
        SetBit(BlockUsb, 0x80, FALSE);
    }
}

static VOID SetPort(PORT Port)
{
    OnPort = Port;
    UpdatePort(TRUE);
}

static VOID CheckBoost(VOID)
{
    UCHAR *Boost = Model[BlockBoost].Register;

    if (Boost[0x40] & 1)
    {
        if (Boost[0x09] & 8)
            return;
        HOST_CHECK(!(Boost[0x53] & 2) && (Boost[0xC0] & 1));
        HOST_CHECK(Model[BlockMisc].Register[0xA2] == 1 && (Model[BlockDc].Register[0xC1] & 7) == 3);
        /* Neither into another supply nor back into the charger, and only for a device that asks */
        HOST_CHECK(OnPort == PortDock || OnPort == PortDockCable);
        HOST_CHECK(!(Model[BlockUsb].Register[0x10] & 0x10));
        HOST_CHECK(Model[BlockUsb].Register[0x40] == 1 && !(Model[BlockUsb].Register[0x62] & 8));
        if ((Boost[0x52] & 7u) < BoostNeeds)
            return;
        Boost[0x09] = 0x0A;
        BoostStarts++;
        /* The chip sees its own voltage as if it came from a charger */
        Plug(TRUE);
    }
    else if (Boost[0x09])
    {
        HOST_CHECK(Model[BlockUsb].Register[0x40] == 1);
        Boost[0x09] = 0;
        Boost[0x10] &= ~4;
        Plug(FALSE);
    }
}

/* The firmware's charge current and voltage are limits */
static VOID ChipWrite(MODEL_BLOCK *Block, UCHAR Register, UCHAR Value)
{
    if (Block == &Model[BlockMemory])
    {
        if (Register != 0x50 && Register != 0x51 && Register != 0x61 && Register != 0x62)
            HostFail("write of gauge register %x", Register);
        Block->Register[Register] = Value;
        return;
    }
    if (Block == &Model[BlockBoost])
    {
        if (Register != 0x40 && Register != 0x52 && Register != 0x53 && Register != 0xC0)
            HostFail("write of converter register %x", Register);
        Block->Register[Register] = Value;
        CheckBoost();
        return;
    }
    if ((Block == &Model[BlockMisc] && Register == 0xA2) || (Block == &Model[BlockDc] && Register == 0xC1))
    {
        Block->Register[Register] = Value;
        return;
    }
    if (Block >= &Model[QCOMBATT_INTERRUPT_BLOCKS])
        HostFail("write to block %u", (ULONG)(Block - Model));
    switch (Register)
    {
        case 0x11: case 0x12: case 0x13: Block->Register[Register] = Value; break;
        case 0x14: Block->Register[0x18] &= ~Value; break;
        case 0x15: Block->Register[0x15] |= Value; break;
        case 0x16: Block->Register[0x15] &= ~Value; break;
        case 0x58: case 0x59: case 0x5A: case 0x62: case 0x67: case 0x68:
            HOST_CHECK(Block == &Model[BlockUsb]);
            Block->Register[Register] = Value;
            UpdatePort(FALSE);
            break;
        case 0x40:
            HOST_CHECK(Block == &Model[BlockUsb] && Value <= 1);
            /* The input never opens to the phone's own 5 V */
            HOST_CHECK(Value || !Model[BlockBoost].Register[0x09]);
            Block->Register[Register] = Value;
            break;
        case 0x42: case 0x51: case 0x61: case 0x70:
            HOST_CHECK(Block == &Model[BlockCharger]);
            HOST_CHECK(Register != 0x42 || Value <= 1);
            HOST_CHECK(Register != 0x51 || (Value | 0x80) == 0xC3);
            HOST_CHECK(Register != 0x61 || Value <= 0x50);
            HOST_CHECK(Register != 0x70 || Value <= 0x79);
            Block->Register[Register] = Value;
            break;
        default: HostFail("write of chip register %x", Register);
    }
}

static BOOLEAN LoseCommand(ULONG *Status)
{
    Commands++;
    if (!Lost)
        return FALSE;
    Lost--;
    *Status = LostStatus;
    return TRUE;
}

static VOID ModelWrite(volatile ULONG *Register, ULONG Value)
{
    ULONG64 Address = Physical(Register);
    MODEL_BLOCK *Block;

    if (Address >= OBSERVER)
    {
        Block = Channel((Address - OBSERVER) / 0x80);
        if ((Address & 0x7F) == 0)
        {
            if ((Value >> 27) != 1 || (Value & 0xF) > 3 || InInterrupt)
                HostFail("bad read command %x", Value);
            if (LoseCommand(&Block->ReadStatus))
                return;
            Block->ReadStatus = Dead ? 3 : 1;
            ChipRead(Block, (UCHAR)(Value >> 4), (Value & 0xF) + 1);
        }
    }
    else
    {
        if (Address < CHANNELS)
            HostFail("write to the arbiter's own registers");
        Block = Channel((Address - CHANNELS) / 0x10000);
        switch (Address & 0xFFFF)
        {
            case 0x000:
                if ((Value >> 27) != 0 || (Value & 0xF) || InInterrupt)
                    HostFail("bad write command %x", Value);
                if (LoseCommand(&Block->WriteStatus))
                    return;
                if (BoostStuck && Block == &Model[BlockBoost])
                {
                    Block->WriteStatus = 3;
                    return;
                }
                Block->WriteStatus = Dead ? 3 : 1;
                if (!Dead)
                    ChipWrite(Block, (UCHAR)(Value >> 4), (UCHAR)Block->WriteData);
                break;
            case 0x004: break;
            case 0x010: Block->WriteData = Value; break;
            case 0x100: Block->Accumulate = Value & 1; break;
            case 0x108: Block->Status &= ~Value; break;
            default: HostFail("write of channel register %x", (ULONG)(Address & 0xFFFF));
        }
    }
    Interrupt();
    if (!InInterrupt)
        Access();
}

PVOID MmMapIoSpace(PHYSICAL_ADDRESS Address, SIZE_T Size, MEMORY_CACHING_TYPE Type)
{
    ULONG Index;

    HOST_CHECK(Type == MmNonCached);
    for (Index = 0; Mapped[Index].Va; ++Index)
        ;
    Mapped[Index].Va = malloc(Size);
    Mapped[Index].Base = Address.QuadPart;
    Mapped[Index].Size = Size;
    Mappings++;
    return Mapped[Index].Va;
}

VOID MmUnmapIoSpace(PVOID Va, SIZE_T Size)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Mapped); ++Index)
    {
        if (Mapped[Index].Va == Va && Mapped[Index].Size == Size)
        {
            free(Va);
            Mapped[Index].Va = NULL;
            Mappings--;
            return;
        }
    }
    HostFail("unmapping what is not mapped");
}

NTSTATUS IoConnectInterrupt(PKINTERRUPT *InterruptObject, PKSERVICE_ROUTINE ServiceRoutine, PVOID Context, PKSPIN_LOCK Lock, ULONG Vector, KIRQL Irql, KIRQL SynchronizeIrql, KINTERRUPT_MODE Mode, BOOLEAN Share, KAFFINITY Affinity, BOOLEAN Save)
{
    (void)Lock; (void)Irql; (void)SynchronizeIrql; (void)Affinity; (void)Save;
    HOST_CHECK(Vector == 513 && Mode == LevelSensitive && Share);
    if (FailConnect)
        return STATUS_INSUFFICIENT_RESOURCES;
    Routine = ServiceRoutine;
    RoutineContext = Context;
    *InterruptObject = (PKINTERRUPT)1;
    return STATUS_SUCCESS;
}

VOID IoDisconnectInterrupt(PKINTERRUPT InterruptObject)
{
    (void)InterruptObject;
    Routine = NULL;
}

VOID KeFlushQueuedDpcs(VOID)
{
    if (Ext->Dpc.DpcData)
        HostRunDpc(&Ext->Dpc);
}

NTSTATUS NTAPI BatteryClassInitializeDevice(PBATTERY_MINIPORT_INFO Miniport, PVOID *ClassData)
{
    if (FailClass)
        return STATUS_INSUFFICIENT_RESOURCES;
    HOST_CHECK(!Class.Context && Miniport->Pdo == Pdo);
    Class = *Miniport;
    *ClassData = &Class;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI BatteryClassUnload(PVOID ClassData)
{
    HOST_CHECK(ClassData == &Class && Class.Context && !Routine);
    memset(&Class, 0, sizeof(Class));
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI BatteryClassStatusNotify(PVOID ClassData)
{
    HOST_CHECK(ClassData == &Class && Class.Context);
    Notified++;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI BatteryClassIoctl(PVOID ClassData, PIRP Irp)
{
    HOST_CHECK(ClassData == &Class);
    if (IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode != IOCTL_BATTERY_QUERY_TAG)
        return STATUS_NOT_SUPPORTED;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI BatteryClassSystemControl(PVOID ClassData, PVOID Library, PDEVICE_OBJECT Device, PIRP Irp, PVOID Disposition)
{
    (void)Irp;
    HOST_CHECK(ClassData == &Class && Library == &Ext->Wmi && Device == Fdo);
    *(PSYSCTL_IRP_DISPOSITION)Disposition = IrpForward;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI BatteryClassQueryWmiDataBlock(PVOID ClassData, PDEVICE_OBJECT Device, PIRP Irp, ULONG Guid, PULONG Lengths, ULONG Size, PUCHAR Buffer)
{
    (void)ClassData; (void)Device; (void)Irp; (void)Guid; (void)Lengths; (void)Size; (void)Buffer;
    return STATUS_WMI_GUID_NOT_FOUND;
}

NTSTATUS NTAPI WmiCompleteRequest(PDEVICE_OBJECT Device, PIRP Irp, NTSTATUS Status, ULONG Used, CCHAR Boost)
{
    (void)Device; (void)Irp; (void)Used; (void)Boost;
    return Status;
}

NTSTATUS NTAPI IoWMIRegistrationControl(PDEVICE_OBJECT Device, ULONG Action)
{
    HOST_CHECK(Device == Fdo);
    Registered += Action == WMIREG_ACTION_REGISTER ? 1 : -1;
    return STATUS_SUCCESS;
}

static VOID Put(ULONG Value)
{
    Value = __builtin_bswap32(Value);
    memcpy(Blob + BlobLength, &Value, 4);
    BlobLength += 4;
}

static VOID PutBytes(const void *Data, ULONG Length)
{
    memcpy(Blob + BlobLength, Data, Length);
    BlobLength = (BlobLength + Length + 3) & ~3u;
}

static VOID Node(PCSTR Name)
{
    Put(1);
    PutBytes(Name, (ULONG)strlen(Name) + 1);
}

static VOID EndNode(VOID)
{
    Put(2);
}

static VOID Property(PCSTR Name, const void *Data, ULONG Length)
{
    Put(3);
    Put(Length);
    Put(StringsLength);
    strcpy(Strings + StringsLength, Name);
    StringsLength += (ULONG)strlen(Name) + 1;
    PutBytes(Data, Length);
}

#define Text(n, s) Property(n, s, sizeof(s))
static VOID Cells(PCSTR Name, ULONG Count, const ULONG *Values)
{
    ULONG Big[16], Index;

    for (Index = 0; Index < Count; ++Index)
        Big[Index] = __builtin_bswap32(Values[Index]);
    Property(Name, Big, Count * 4);
}
#define Numbers(n, ...) Cells(n, sizeof((ULONG[]){__VA_ARGS__}) / 4, (ULONG[]){__VA_ARGS__})

static VOID BuildTree(VOID)
{
    ULONG Header[10], Index, StructureEnd;

    memset(Blob, 0, sizeof(Blob));
    StringsLength = 0;
    BlobLength = 56;
    Node("");
    if (OtherPhone)
        Text("compatible", "google,other");
    else
        Text("compatible", "google,sargo\0qcom,sdm670");
    Numbers("#address-cells", 1);
    Numbers("#size-cells", 1);
    if (!NoBatteryNode)
    {
        Node("battery");
        Text("compatible", "simple-battery");
        Numbers("voltage-min-design-microvolt", 3312000);
        Numbers("voltage-max-design-microvolt", 4400000);
        Numbers("charge-full-design-microamp-hours", 3000000);
        Numbers("phandle", 9);
        EndNode();
    }
    Node("spmi@c440000");
    Text("compatible", "qcom,spmi-pmic-arb");
    Text("reg-names", "core\0chnls\0obsrvr\0intr\0cnfg");
    Numbers("reg", CORE, 0x1100, CHANNELS, 0x2000000, OBSERVER, 0x100000, 0xe700000, 0xa0000, CONFIG, 0x26000);
    Numbers("#address-cells", 2);
    Numbers("#size-cells", 0);
    Node("pmic@0");
    Numbers("reg", 0, 0);
    Numbers("#address-cells", 1);
    Numbers("#size-cells", 0);
    Node("charger@1000");
    Text("compatible", "qcom,pm660-charger");
    Numbers("reg", 0x1000);
    Numbers("monitored-battery", 9);
    EndNode();
    EndNode();
    EndNode();
    EndNode();
    Put(9);
    StructureEnd = BlobLength;
    PutBytes(Strings, StringsLength);
    Header[0] = 0xd00dfeed; Header[1] = BlobLength; Header[2] = 56; Header[3] = StructureEnd; Header[4] = 40;
    Header[5] = 17; Header[6] = 16; Header[7] = 0; Header[8] = StringsLength; Header[9] = StructureEnd - 56;
    for (Index = 0; Index < 10; ++Index)
        Header[Index] = __builtin_bswap32(Header[Index]);
    memcpy(Blob, Header, sizeof(Header));
}

static ULONG FindCompatible(PFDT_DRIVER_TREE Tree, ULONG Parent, PCSTR Name)
{
    ULONG Child, Found, Length;
    const VOID *Value;

    for (Child = FdtFirstChild(&Tree->Fdt, Parent); Child != FDT_NO_NODE; Child = FdtNextSibling(&Tree->Fdt, Child))
    {
        Value = FdtGetProperty(&Tree->Fdt, Child, "compatible", &Length);
        if (Value && FdtStringListContains(Value, Length, Name))
            return Child;
        Found = FindCompatible(Tree, Child, Name);
        if (Found != FDT_NO_NODE)
            return Found;
    }
    return FDT_NO_NODE;
}

NTSTATUS NTAPI FdtDriverOpen(PDEVICE_OBJECT Device, PFDT_DRIVER_TREE Tree)
{
    HOST_CHECK(Device == Pdo);
    BuildTree();
    memset(Tree, 0, sizeof(*Tree));
    if (!FdtOpen(Blob, sizeof(Blob), &Tree->Fdt))
        HostFail("the test's device tree is not valid");
    Tree->Node = FindCompatible(Tree, FdtRootNode(&Tree->Fdt), "qcom,pm660-charger");
    HOST_CHECK(Tree->Node != FDT_NO_NODE);
    return STATUS_SUCCESS;
}

VOID NTAPI FdtDriverClose(PFDT_DRIVER_TREE Tree)
{
    memset(Tree, 0, sizeof(*Tree));
    memset(Blob, 0xCC, sizeof(Blob));
}

static NTSTATUS NTAPI PdoDispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    NTSTATUS Status = IoGetCurrentIrpStackLocation(Irp)->MajorFunction == IRP_MJ_PNP ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;

    (void)Device;
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS NTAPI Hold(PDEVICE_OBJECT Device, PIRP Irp, PVOID Context)
{
    (void)Device; (void)Irp; (void)Context;
    return STATUS_MORE_PROCESSING_REQUIRED;
}

BOOLEAN IoForwardIrpSynchronously(PDEVICE_OBJECT Device, PIRP Irp)
{
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, Hold, NULL, TRUE, TRUE, TRUE);
    HOST_CHECK(IoCallDriver(Device, Irp) != STATUS_PENDING);
    return TRUE;
}

static NTSTATUS Send(PIRP Irp, UCHAR Major, UCHAR Minor)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    Stack->MajorFunction = Major;
    Stack->MinorFunction = Minor;
    Stack->DeviceObject = Fdo;
    return Driver.MajorFunction[Major](Fdo, Irp);
}

static NTSTATUS Pnp(UCHAR Minor)
{
    PIRP Irp = HostAllocateIrp(2);
    ULONG64 Storage[16] = { 0 };
    PCM_RESOURCE_LIST List = (PCM_RESOURCE_LIST)Storage;
    NTSTATUS Status;

    List->Count = 1;
    List->List[0].PartialResourceList.Count = 1;
    List->List[0].PartialResourceList.PartialDescriptors[0].Type = CmResourceTypeInterrupt;
    List->List[0].PartialResourceList.PartialDescriptors[0].ShareDisposition = CmResourceShareShared;
    List->List[0].PartialResourceList.PartialDescriptors[0].u.Interrupt.Vector = 513;
    List->List[0].PartialResourceList.PartialDescriptors[0].u.Interrupt.Level = 5;
    IoGetCurrentIrpStackLocation(Irp)->Parameters.StartDevice.AllocatedResourcesTranslated = List;
    Status = Send(Irp, IRP_MJ_PNP, Minor);
    free(Irp);
    return Status;
}

static VOID Put16(ULONG Block, UCHAR Register, USHORT Value)
{
    memcpy(Model[Block].Register + Register, &Value, 2);
}

/* As the boot loader of a Pixel 3a leaves them */
static const struct { UCHAR Block, Register, Value; } FirmwarePort[] =
{
    { BlockBoost, 0x40, 0x00 }, { BlockBoost, 0x52, 0x00 }, { BlockBoost, 0x53, 0x2A }, { BlockBoost, 0xC0, 0x00 },
    { BlockMisc, 0xA2, 0x00 }, { BlockDc, 0xC1, 0xC0 }, { BlockUsb, 0x58, 0xCA }, { BlockUsb, 0x59, 0x31 },
    { BlockUsb, 0x5A, 0x7F }, { BlockUsb, 0x62, 0x1D }, { BlockUsb, 0x67, 0xFF }, { BlockUsb, 0x68, 0x24 },
};

static VOID SetFirmwarePort(VOID)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(FirmwarePort); ++Index)
        Model[FirmwarePort[Index].Block].Register[FirmwarePort[Index].Register] = FirmwarePort[Index].Value;
    Model[BlockBoost].Register[0x10] = 0x40;
}

/* The values are those of a Pixel 3a with a full battery on a USB port */
static VOID Boot(VOID)
{
    static const USHORT Numbers[BlockCount] = { 0x10, 0x13, 0x40, 0x16, 0x41, 0x44, 0x11, 0x14 };
    ULONG Index;

    memset(Model, 0, sizeof(Model));
    memset(Sram, 0, sizeof(Sram));
    memset(Map, 0, sizeof(Map));
    memset(Owner, 0, sizeof(Owner));
    for (Index = 0; Index < BlockCount; ++Index)
        Map[FIRST_CHANNEL + Index] = (Numbers[Index] << 8) | (1 << 24);
    /* The same blocks for another processor, first */
    Map[2] = Map[FIRST_CHANNEL];
    Owner[2] = 3;
    Version = 0x50000000;
    Model[BlockCharger].Register[0x06] = 0x45;
    Model[BlockUsb].Register[0x10] = 0x10;
    Model[BlockMisc].Register[0x0B] = 0x95;
    /* Left on by Android */
    Model[BlockLevel].Register[0x15] = 0xFF;
    Model[BlockLevel].Register[0x09] = Model[BlockLevel].Register[0x0A] = 0xFF;
    Put16(BlockInfo, 0x50, 0x04A5);
    Put16(BlockInfo, 0xA0, 0x89E0);
    Put16(BlockInfo, 0xA2, 0x0094);
    Sram[58] = 0x00000B3F;
    Sram[79] = 0x09000000;
    Model[BlockCharger].Register[0x42] = 0;
    Model[BlockCharger].Register[0x51] = 0xC3;
    Model[BlockCharger].Register[0x61] = 0x50;
    Model[BlockCharger].Register[0x70] = 0x79;
    SetFirmwarePort();
    BoostNeeds = BoostStarts = 0;
    BoostStuck = FALSE;
    OnPort = PortPc;
    UpdatePort(FALSE);
    HostSetInterruptTime(10000000000ull);
    PowerOffs = 0;
    OtherPhone = Dead = NoBatteryNode = FailConnect = FailClass = NeverReady = FALSE;
    Torn = BeatChanges = WordReads = Interrupts = Notified = PlugAt = Accesses = 0;
    HOST_CHECK(NT_SUCCESS(Driver.DriverExtension->AddDevice(&Driver, Pdo)));
    Fdo = Driver.DeviceObject;
    Ext = Fdo->DeviceExtension;
}

static VOID Start(VOID)
{
    HOST_CHECK(Pnp(IRP_MN_START_DEVICE) == STATUS_SUCCESS);
    HOST_CHECK(Class.Context == Ext && Registered == 1 && Mappings == 2 * BlockCount);
    HOST_CHECK(!(Model[BlockMemory].Register[0x50] & 0x80));
}

static VOID CheckFirmwareSettings(VOID)
{
    const UCHAR *Charger = Model[BlockCharger].Register;
    ULONG Index;

    HOST_CHECK(!Charger[0x42] && Charger[0x51] == 0xC3 && Charger[0x61] == 0x50 && Charger[0x70] == 0x79);
    HOST_CHECK(!Model[BlockUsb].Register[0x40]);
    for (Index = 0; Index < RTL_NUMBER_OF(FirmwarePort); ++Index)
        HOST_CHECK_MSG(Model[FirmwarePort[Index].Block].Register[FirmwarePort[Index].Register] == FirmwarePort[Index].Value,
                       "port register %x is %x", FirmwarePort[Index].Register,
                       Model[FirmwarePort[Index].Block].Register[FirmwarePort[Index].Register]);
}

static VOID Remove(VOID)
{
    ULONG Index;

    HOST_CHECK(Pnp(IRP_MN_REMOVE_DEVICE) == STATUS_SUCCESS);
    HOST_CHECK(!Routine && !Mappings && !Class.Context && !Registered && !Driver.DeviceObject);
    HOST_CHECK(!WatcherLives && !ShutdownNotices && !InterfaceOn);
    if (!Dead)
        CheckFirmwareSettings();
    for (Index = 0; Index < QCOMBATT_INTERRUPT_BLOCKS; ++Index)
        HOST_CHECK(!Model[Index].Accumulate);
}

static BATTERY_STATUS Query(VOID)
{
    BATTERY_STATUS Status;
    ULONG Tag;

    HOST_CHECK(Class.QueryTag(Class.Context, &Tag) == STATUS_SUCCESS && Tag != BATTERY_TAG_INVALID);
    HOST_CHECK(Class.QueryStatus(Class.Context, Tag, &Status) == STATUS_SUCCESS);
    return Status;
}

static ULONG QueryNumber(BATTERY_QUERY_INFORMATION_LEVEL Level, LONG Rate)
{
    ULONG Value = 0, Length = 0;

    HOST_CHECK(Class.QueryInformation(Class.Context, 1, Level, Rate, &Value, 3, &Length) == STATUS_BUFFER_TOO_SMALL);
    HOST_CHECK(Class.QueryInformation(Class.Context, 1, Level, Rate, &Value, 4, &Length) == STATUS_SUCCESS && Length == 4);
    return Value;
}

static BATTERY_INFORMATION QueryStatic(VOID)
{
    BATTERY_INFORMATION Information;
    ULONG Length;

    HOST_CHECK(Class.QueryInformation(Class.Context, 1, BatteryInformation, 0, &Information, sizeof(Information), &Length) == STATUS_SUCCESS);
    HOST_CHECK(Length == sizeof(Information) && !memcmp(Information.Chemistry, "LION", 4));
    HOST_CHECK(Information.Capabilities == BATTERY_SYSTEM_BATTERY);
    return Information;
}

static VOID TestReport(VOID)
{
    BATTERY_INFORMATION Information;
    BATTERY_STATUS Status;
    WCHAR Name[32];
    ULONG Length;

    Boot();
    Start();
    Information = QueryStatic();
    HOST_CHECK(Information.DesignedCapacity == 11568 && Information.FullChargedCapacity == 11101);
    HOST_CHECK(!Information.CycleCount && Information.DefaultAlert1 < Information.DefaultAlert2);
    HOST_CHECK(QueryNumber(BatteryTemperature, 0) == 2972);
    HOST_CHECK(Class.QueryInformation(Class.Context, 1, BatteryDeviceName, 0, Name, sizeof(Name), &Length) == STATUS_SUCCESS);
    HOST_CHECK(Class.QueryInformation(Class.Context, 2, BatteryDeviceName, 0, Name, sizeof(Name), &Length) == STATUS_NO_SUCH_DEVICE);
    HOST_CHECK(Class.QueryInformation(Class.Context, 1, BatteryManufactureDate, 0, Name, sizeof(Name), &Length) == STATUS_INVALID_DEVICE_REQUEST);

    /* Full, on the port */
    Status = Query();
    HOST_CHECK(Status.PowerState == BATTERY_POWER_ON_LINE && Status.Rate == 0);
    HOST_CHECK(Status.Capacity == 11101 && Status.Voltage == 4308);
    HOST_CHECK(QueryNumber(BatteryEstimatedTime, 0) == BATTERY_UNKNOWN_TIME);
    HOST_CHECK(QueryNumber(BatteryEstimatedTime, -11101) == 3600);

    /* Charging is finished, but the phone takes more than the port gives */
    Put16(BlockInfo, 0xA2, 2048);
    HOST_CHECK(Query().PowerState == (BATTERY_POWER_ON_LINE | BATTERY_DISCHARGING));

    /* 1 A into the battery at half charge */
    Model[BlockCharger].Register[0x06] = 0x43;
    Model[BlockLevel].Register[0x09] = Model[BlockLevel].Register[0x0A] = 0x80;
    Put16(BlockInfo, 0xA2, (USHORT)-2048);
    Status = Query();
    HOST_CHECK(Status.PowerState == (BATTERY_POWER_ON_LINE | BATTERY_CHARGING));
    HOST_CHECK(Status.Rate == 4307 && Status.Capacity == 11101 * 128 / 255);
    HOST_CHECK(QueryNumber(BatteryEstimatedTime, 0) == BATTERY_UNKNOWN_TIME);

    /* The port gives less than the phone takes */
    Put16(BlockInfo, 0xA2, 2048);
    HOST_CHECK(Query().PowerState == (BATTERY_POWER_ON_LINE | BATTERY_DISCHARGING));
    /* Charging is off */
    Put16(BlockInfo, 0xA2, 0);
    Model[BlockCharger].Register[0x06] = 0x47;
    HOST_CHECK(Query().PowerState == BATTERY_POWER_ON_LINE);

    Plug(FALSE);
    Put16(BlockInfo, 0xA2, 2048);
    Status = Query();
    HOST_CHECK(Status.PowerState == BATTERY_DISCHARGING && Status.Rate == -4307);
    Length = QueryNumber(BatteryEstimatedTime, 0);
    HOST_CHECK(Length > 4600 && Length < 4700);
    Model[BlockLevel].Register[0x09] = Model[BlockLevel].Register[0x0A] = 12;
    /* The critical level is for the system to judge */
    HOST_CHECK(Query().PowerState == BATTERY_DISCHARGING);
    Remove();
}

static VOID TestHistory(VOID)
{
    Boot();
    Sram[74] = 0x12340000 | 2500;
    Sram[75] = Sram[76] = Sram[77] = Sram[78] = (121 << 16) | 120;
    BeatChanges = 2;
    Start();
    HOST_CHECK(QueryStatic().FullChargedCapacity == 9640 && QueryStatic().CycleCount == 120);
    HOST_CHECK(WordReads == 9);
    Remove();

    /* A learned capacity that makes no sense, then a gauge without a profile, then one that is busy or silent */
    Boot();
    Sram[74] = 300;
    Start();
    HOST_CHECK(QueryStatic().FullChargedCapacity == 11101);
    Remove();
    Boot();
    Sram[79] = 0;
    Start();
    HOST_CHECK(QueryStatic().FullChargedCapacity == 11568);
    Remove();
    Boot();
    Model[BlockMemory].Register[0x50] = 0x80;
    HOST_CHECK(Pnp(IRP_MN_START_DEVICE) == STATUS_SUCCESS);
    HOST_CHECK(!WordReads && Model[BlockMemory].Register[0x50] == 0x80);
    HOST_CHECK(QueryStatic().FullChargedCapacity == 11568);
    Remove();
    Boot();
    NeverReady = TRUE;
    Start();
    HOST_CHECK(!WordReads && QueryStatic().FullChargedCapacity == 11568);
    Remove();
    Boot();
    NoBatteryNode = TRUE;
    Start();
    HOST_CHECK(QueryStatic().DesignedCapacity == BATTERY_UNKNOWN_CAPACITY && QueryStatic().FullChargedCapacity == 11084);
    Remove();
}

static VOID TestBadReads(VOID)
{
    BATTERY_STATUS Status;
    ULONG Tag;

    Boot();
    Start();
    Torn = QCOMBATT_LEVEL_TRIES - 1;
    HOST_CHECK(Query().Capacity == 11101);
    Torn = QCOMBATT_LEVEL_TRIES;
    HOST_CHECK(!NT_SUCCESS(Class.QueryStatus(Class.Context, 1, &Status)));
    HOST_CHECK(Class.QueryStatus(Class.Context, 7, &Status) == STATUS_NO_SUCH_DEVICE);
    Model[BlockInfo].Register[0x07] = 2;
    HOST_CHECK(Class.QueryTag(Class.Context, &Tag) == STATUS_NO_SUCH_DEVICE && Tag == BATTERY_TAG_INVALID);
    HOST_CHECK(Class.QueryStatus(Class.Context, 1, &Status) == STATUS_NO_SUCH_DEVICE);
    Model[BlockInfo].Register[0x07] = 0;
    Query();
    Dead = TRUE;
    HOST_CHECK(!NT_SUCCESS(Class.QueryStatus(Class.Context, 1, &Status)));
    Remove();
}

static VOID TestLostCommands(VOID)
{
    MODEL_BLOCK *Block = &Model[BlockInfo];
    QCOM_SPMI_BLOCK Access = { 0 };
    UCHAR Value;

    Boot();
    Start();
    Access = Ext->Blocks[BlockInfo];
    Block->Register[0x07] = 0;
    LostStatus = 9;
    Lost = 3;
    Commands = 0;
    HOST_CHECK(QcomSpmiRead(&Access, 0x07, &Value, 1) == STATUS_SUCCESS && Value == 0 && Commands == 4);
    Lost = 4;
    Commands = 0;
    HOST_CHECK(QcomSpmiRead(&Access, 0x07, &Value, 1) == STATUS_IO_DEVICE_ERROR && Commands == 4 && !Lost);
    /* Another processor owns it: asking again changes nothing */
    LostStatus = 5;
    Lost = 1;
    Commands = 0;
    HOST_CHECK(QcomSpmiRead(&Access, 0x07, &Value, 1) == STATUS_IO_DEVICE_ERROR && Commands == 1);
    Remove();
}

static VOID TestInterrupts(VOID)
{
    ULONG At, Before;
    BOOLEAN Done;

    Boot();
    Start();
    HOST_CHECK(Model[BlockLevel].Register[0x15] == SOC_LEVEL_CHANGED && !Interrupts);
    for (At = 1; At <= 4; ++At)
    {
        Plug(!(At & 1));
        HOST_CHECK(Interrupts == At && Ext->Dpc.DpcData);
        HostRunDpc(&Ext->Dpc);
        HOST_CHECK(Notified == At);
    }
    SetBit(BlockCharger, CHARGER_STATE_CHANGED, TRUE);
    HostRunDpc(&Ext->Dpc);
    SetBit(BlockCharger, CHARGER_STATE_CHANGED, FALSE);
    SetBit(BlockLevel, SOC_LEVEL_CHANGED, TRUE);
    HostRunDpc(&Ext->Dpc);
    HOST_CHECK(Notified == 6 && !Ext->Dpc.DpcData);
    Remove();

    /* The cable moves at every point of a start, of the work on an interrupt and of a removal */
    for (At = 1, Done = FALSE; !Done; ++At)
    {
        Boot();
        PlugAt = At;
        Start();
        while (Ext->Dpc.DpcData)
            HostRunDpc(&Ext->Dpc);
        Done = Accesses < PlugAt;
        PlugAt = 0;
        Before = Notified;
        Plug(!(Model[BlockUsb].Register[0x10] & 0x10));
        HOST_CHECK_MSG(Ext->Dpc.DpcData, "lost after a change at %u of the start", At);
        Accesses = 0;
        PlugAt = 1 + At % 24;
        while (Ext->Dpc.DpcData)
            HostRunDpc(&Ext->Dpc);
        HOST_CHECK(Notified > Before);
        PlugAt = 0;
        Plug(!(Model[BlockUsb].Register[0x10] & 0x10));
        HOST_CHECK_MSG(Ext->Dpc.DpcData, "lost after a change at %u of the DPC", 1 + At % 24);
        PlugAt = Accesses + At;
        Remove();
    }
    HOST_CHECK(At > 50);
}

static VOID TestRefusals(VOID)
{
    ULONG Case;

    for (Case = 0; Case < 5; ++Case)
    {
        Boot();
        switch (Case)
        {
            case 0: Version = 0x70000000; break;
            case 1: Owner[FIRST_CHANNEL + BlockMemory] = 2; break;
            case 2: Map[FIRST_CHANNEL + BlockUsb] = 0; break;
            case 3: FailClass = TRUE; break;
            case 4: NoBatteryNode = TRUE; Sram[79] = 0; break;
        }
        HOST_CHECK_MSG(!NT_SUCCESS(Pnp(IRP_MN_START_DEVICE)), "case %u", Case);
        HOST_CHECK(!Routine && !Mappings && !Class.Context);
        Remove();
    }

    /* The class polls when there is no interrupt */
    Boot();
    FailConnect = TRUE;
    Start();
    HOST_CHECK(Query().Capacity == 11101 && !Model[BlockUsb].Accumulate);
    HOST_CHECK(Class.SetStatusNotify(Class.Context, 1, NULL) == STATUS_NOT_SUPPORTED);
    Remove();
}

static VOID TestRequests(VOID)
{
    PIRP Irp;
    ULONG Index;
    static const struct { UCHAR Major; ULONG Code; NTSTATUS Status; } Requests[] =
    {
        { IRP_MJ_CREATE, 0, STATUS_SUCCESS },
        { IRP_MJ_DEVICE_CONTROL, IOCTL_BATTERY_QUERY_TAG, STATUS_SUCCESS },
        { IRP_MJ_DEVICE_CONTROL, 0x1234, STATUS_NOT_SUPPORTED },
        { IRP_MJ_SYSTEM_CONTROL, 0, STATUS_NOT_SUPPORTED },
        { IRP_MJ_CLOSE, 0, STATUS_SUCCESS },
    };

    Boot();
    Start();
    for (Index = 0; Index < RTL_NUMBER_OF(Requests); ++Index)
    {
        Irp = HostAllocateIrp(2);
        IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode = Requests[Index].Code;
        HOST_CHECK_MSG(Send(Irp, Requests[Index].Major, 0) == Requests[Index].Status, "request %u", Index);
        free(Irp);
    }
    HOST_CHECK(Pnp(IRP_MN_STOP_DEVICE) == STATUS_SUCCESS && !Mappings && !Class.Context);
    Irp = HostAllocateIrp(2);
    IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode = IOCTL_BATTERY_QUERY_TAG;
    HOST_CHECK(Send(Irp, IRP_MJ_DEVICE_CONTROL, 0) == STATUS_NOT_SUPPORTED);
    free(Irp);
    Start();
    Query();
    HOST_CHECK(Pnp(IRP_MN_SURPRISE_REMOVAL) == STATUS_SUCCESS);
    Remove();
}

static VOID Set(ULONG MilliVolts, LONG Celsius, UCHAR Level, LONG MilliAmps)
{
    ULONG Value;

    for (Value = 0; Value < 0xFFFF && Value * 122070ull / 1000000 < MilliVolts; ++Value)
        ;
    Put16(BlockInfo, 0xA0, (USHORT)Value);
    Put16(BlockInfo, 0x50, (USHORT)((2732 + Celsius * 10 + 2) * 2 / 5));
    Model[BlockLevel].Register[0x09] = Model[BlockLevel].Register[0x0A] = Level;
    /* The gauge counts a discharge as positive */
    Put16(BlockInfo, 0xA2, (USHORT)(SHORT)(-MilliAmps * 2048 / 1000));
}

static BOOLEAN Charges(VOID)
{
    const UCHAR *Charger = Model[BlockCharger].Register;

    return (Charger[0x51] & 0x80) || !(Charger[0x42] & 1);
}

static VOID TestEmpty(VOID)
{
    ULONG Before;

    Boot();
    Start();
    Plug(FALSE);
    Set(3310, 25, 20, -300);
    Pass(60);
    HOST_CHECK(Query().PowerState == BATTERY_DISCHARGING && WatcherWait == WATCH_LOW_SECONDS);
    /* A load pulls the voltage down for a moment */
    Set(3250, 25, 20, -2000);
    Pass(WATCH_LOW_SECONDS * (EMPTY_POINTS - 1));
    HOST_CHECK(Query().PowerState == BATTERY_DISCHARGING);
    Set(3400, 25, 20, -300);
    Pass(WATCH_LOW_SECONDS);
    Set(3250, 25, 20, -300);
    Pass(WATCH_LOW_SECONDS * (EMPTY_POINTS - 1));
    HOST_CHECK(Query().PowerState == BATTERY_DISCHARGING);
    /* The gauge still says 8 percent, and is told apart from the voltage */
    Before = Notified;
    Pass(WATCH_LOW_SECONDS);
    HOST_CHECK(Query().PowerState == (BATTERY_DISCHARGING | BATTERY_CRITICAL) && Notified == Before + 1);
    HOST_CHECK(Query().Capacity == 11101 * 20 / 255 && !PowerOffs);
    /* It recovers without the load, but is empty until it has a supply */
    Set(3600, 25, 20, -10);
    Pass(60);
    HOST_CHECK(Query().PowerState & BATTERY_CRITICAL);
    /* The system did nothing */
    Set(3090, 25, 0, -300);
    Pass(WATCH_LOW_SECONDS * (EMPTY_POINTS + 5));
    HOST_CHECK(PowerOffs == 1);
    Plug(TRUE);
    Set(3600, 25, 20, 400);
    Pass(20);
    HOST_CHECK(Query().PowerState == (BATTERY_POWER_ON_LINE | BATTERY_CHARGING));
    /* The port gives less than the phone takes */
    Set(3200, 25, 20, -400);
    Pass(20);
    HOST_CHECK(Query().PowerState == (BATTERY_POWER_ON_LINE | BATTERY_DISCHARGING | BATTERY_CRITICAL));
    Remove();

    /* The gauge says empty at a voltage that is not */
    Boot();
    Start();
    Plug(FALSE);
    Set(3500, 25, 0, -300);
    Pass(WATCH_SECONDS * (EMPTY_POINTS + 1));
    HOST_CHECK(Query().PowerState & BATTERY_CRITICAL);
    HOST_CHECK(!PowerOffs);
    Remove();
}

static VOID TestChargeTable(VOID)
{
    static const struct { LONG Celsius; ULONG MilliVolts; ULONG MilliAmps, Limit; } Cases[] =
    {
        /* The firmware's 2 A hold where Android's table allows more */
        { 25, 3800, 2000, 4200 }, { 25, 4250, 2000, 4300 }, { 25, 4350, 1475, 4395 },
        { 15, 3800, 1475, 4200 }, { 15, 4250, 875, 4300 }, { 5, 3800, 875, 4200 }, { 5, 4250, 300, 4300 },
        { 5, 4350, 300, 4300 }, { 44, 3800, 2000, 4200 }, { 44, 4350, 1475, 4395 }, { 47, 4350, 1475, 4300 },
        { 50, 3800, 875, 4200 }, { 50, 4350, 875, 4200 }, { -1, 3800, 0, 0 }, { 55, 3800, 0, 0 }, { 70, 4200, 0, 0 },
    };
    const UCHAR *Charger = Model[BlockCharger].Register;
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Cases); ++Index)
    {
        Boot();
        Set(Cases[Index].MilliVolts, Cases[Index].Celsius, 128, 500);
        Start();
        Plug(TRUE);
        Pass(20);
        HOST_CHECK_MSG(Charges() == (Cases[Index].MilliAmps != 0), "case %u", Index);
        if (Cases[Index].MilliAmps)
        {
            HOST_CHECK_MSG(Charger[0x61] * 25u == Cases[Index].MilliAmps, "case %u: %u mA", Index, Charger[0x61] * 25);
            HOST_CHECK_MSG((34875 + Charger[0x70] * 75u) / 10 <= Cases[Index].Limit &&
                           (34875 + Charger[0x70] * 75u) / 10 + 8 > Cases[Index].Limit, "case %u: code %x", Index, Charger[0x70]);
        }
        Remove();
    }

    /* A tier holds while the battery charges, although the voltage falls with the current */
    Boot();
    Set(4190, 25, 200, 1500);
    Start();
    Plug(TRUE);
    Pass(20);
    HOST_CHECK(Charger[0x70] == CHARGER_VOLTAGE_CODE(4300));
    Set(4150, 25, 200, 900);
    Pass(20);
    HOST_CHECK(Charger[0x70] == CHARGER_VOLTAGE_CODE(4300));
    Plug(FALSE);
    Set(4000, 25, 180, -300);
    Pass(20);
    HOST_CHECK(Charger[0x70] == CHARGER_VOLTAGE_CODE(4200));

    /* It charges again one degree inside the limits */
    Set(3800, 55, 128, 0);
    Plug(TRUE);
    Pass(20);
    HOST_CHECK(!Charges());
    Set(3800, 54, 128, 0);
    Pass(20);
    HOST_CHECK(!Charges());
    Set(3800, 53, 128, 0);
    Pass(20);
    HOST_CHECK(Charges());

    /* A battery that cannot be read does not charge */
    Model[BlockInfo].Register[0x07] = 0;
    Torn = MAXULONG;
    Pass(WATCH_SECONDS * (WATCH_FAILURES - 1));
    HOST_CHECK(Charges());
    Pass(WATCH_SECONDS);
    HOST_CHECK(!Charges());
    Torn = 0;
    Pass(WATCH_SECONDS);
    HOST_CHECK(Charges());
    Remove();

    /* Another phone has another battery */
    Boot();
    OtherPhone = TRUE;
    Start();
    Set(3800, 60, 128, 500);
    Pass(60);
    CheckFirmwareSettings();
    Remove();
}

static VOID TestDefender(VOID)
{
    Boot();
    Start();
    Plug(TRUE);
    Set(4350, 36, 255, 0);
    Pass(DEFEND_SECONDS - 60);
    HOST_CHECK(Charges() && !Model[BlockUsb].Register[0x40]);
    /* The time starts again after it cooled */
    Set(4350, 30, 255, 0);
    Pass(20);
    Set(4350, 36, 255, 0);
    Pass(DEFEND_SECONDS - 60);
    HOST_CHECK(Charges() && !Model[BlockUsb].Register[0x40]);
    Pass(120);
    HOST_CHECK(!Charges() && Model[BlockUsb].Register[0x40] == 1);
    Set(4100, 36, 255 * 81 / 100 + 1, -300);
    Pass(20);
    HOST_CHECK(Model[BlockUsb].Register[0x40] == 1);
    Set(4100, 36, 255 * 80 / 100, -300);
    Pass(20);
    HOST_CHECK(!Charges() && !Model[BlockUsb].Register[0x40]);
    Set(4090, 36, 255 * 78 / 100, 0);
    Pass(20);
    HOST_CHECK(Charges() && !Model[BlockUsb].Register[0x40]);
    Set(4100, 36, 255 * 80 / 100, 0);
    Pass(20);
    HOST_CHECK(!Charges());
    Set(4100, 28, 255 * 80 / 100, 0);
    Pass(20);
    HOST_CHECK(Charges());

    /* Draining ends with the cable, with the driver and with the system */
    Set(4350, 36, 255, 0);
    Pass(DEFEND_SECONDS + 60);
    HOST_CHECK(Model[BlockUsb].Register[0x40] == 1);
    Plug(FALSE);
    Pass(20);
    HOST_CHECK(Charges() && !Model[BlockUsb].Register[0x40]);
    Plug(TRUE);
    Pass(DEFEND_SECONDS + 60);
    HOST_CHECK(Model[BlockUsb].Register[0x40] == 1);
    Remove();
}

static BOOLEAN Supplies(VOID)
{
    return (Model[BlockBoost].Register[0x40] & 1) && (Model[BlockBoost].Register[0x09] & 8);
}

/* What the interrupts of a change make the driver do */
static VOID Settle(VOID)
{
    ULONG Loops;

    for (Loops = 0; Ext->Dpc.DpcData; ++Loops)
    {
        HOST_CHECK(Loops < 8);
        HostRunDpc(&Ext->Dpc);
        RunWatcher();
    }
}

static VOID TestDock(VOID)
{
    const UCHAR *Boost = Model[BlockBoost].Register;
    ULONG Case;
    PIRP Irp;

    /* The PC's cable is replaced by a dock without a charger, and the other way round */
    Boot();
    Start();
    HOST_CHECK(!Supplies() && !(Model[BlockUsb].Register[0x68] & 7));
    Set(4000, 25, 200, -500);
    Plug(FALSE);
    SetPort(PortEmpty);
    Settle();
    HOST_CHECK(!Supplies());
    SetPort(PortDock);
    Settle();
    HOST_CHECK(Supplies() && BoostStarts == 1 && Boost[0x52] == 5);
    HOST_CHECK(Query().PowerState == BATTERY_DISCHARGING);
    HOST_CHECK(WatcherWait == WATCH_LOW_SECONDS);
    Pass(DEFEND_SECONDS / 60);
    HOST_CHECK(Supplies() && BoostStarts == 1 && Model[BlockUsb].Register[0x40] == 1);
    SetPort(PortEmpty);
    Settle();
    HOST_CHECK(!Supplies() && !Model[BlockUsb].Register[0x40]);
    SetPort(PortPc);
    Plug(TRUE);
    Settle();
    HOST_CHECK(!Supplies() && (Query().PowerState & BATTERY_POWER_ON_LINE));
    Remove();

    /* A dock that is there from the start, on a cable with a chip, and that takes much current at first */
    for (Case = 0; Case < 2; ++Case)
    {
        Boot();
        Plug(FALSE);
        SetPort(Case ? PortDockCable : PortDock);
        BoostNeeds = Case ? 3 : 1;
        Start();
        HOST_CHECK(Supplies() && BoostStarts == 1 && Boost[0x52] == 5);
        Remove();
        HOST_CHECK(!Supplies());
    }

    /* Neither for a serial cable nor for headphones */
    for (Case = PortDebug; Case <= PortAudio; ++Case)
    {
        Boot();
        Plug(FALSE);
        SetPort(Case);
        Start();
        Pass(20);
        HOST_CHECK(!BoostStarts);
        Remove();
    }

    /* A short circuit: once, and again only for the next device */
    Boot();
    Plug(FALSE);
    SetPort(PortDock);
    BoostNeeds = 100;
    Start();
    Pass(60);
    HOST_CHECK(!Supplies() && !Boost[0x40] && !BoostStarts && !Model[BlockUsb].Register[0x40]);
    BoostNeeds = 0;
    Pass(20);
    HOST_CHECK(!BoostStarts);
    SetPort(PortEmpty);
    Settle();
    SetPort(PortDock);
    Settle();
    HOST_CHECK(Supplies());
    Model[BlockBoost].Register[0x10] |= 4;
    Pass(20);
    HOST_CHECK(!Supplies() && BoostStarts == 1);
    SetPort(PortEmpty);
    Settle();
    SetPort(PortDock);
    Settle();
    HOST_CHECK(Supplies() && BoostStarts == 2);

    /* The chip does not take the command to turn it off: the input stays closed until it does */
    BoostStuck = TRUE;
    SetPort(PortEmpty);
    Settle();
    HOST_CHECK(Supplies());
    BoostStuck = FALSE;
    Pass(20);
    HOST_CHECK(!Supplies() && !Model[BlockUsb].Register[0x40]);

    /* The phone needs what is left of the battery */
    SetPort(PortDock);
    Settle();
    HOST_CHECK(Supplies());
    Set(3250, 25, 10, -900);
    Pass(20);
    HOST_CHECK(!Supplies() && (Query().PowerState & BATTERY_CRITICAL));
    Remove();

    /* A system that crashed left it on, then the system shuts down */
    Boot();
    Plug(FALSE);
    Model[BlockBoost].Register[0x40] = 1;
    Model[BlockBoost].Register[0x09] = 0x0A;
    Model[BlockUsb].Register[0x40] = 1;
    Model[BlockUsb].Register[0x10] = 0x10;
    Start();
    HOST_CHECK(!Supplies());
    SetPort(PortDock);
    Settle();
    HOST_CHECK(Supplies());
    Irp = HostAllocateIrp(2);
    HOST_CHECK(Send(Irp, IRP_MJ_SHUTDOWN, 0) == STATUS_SUCCESS);
    free(Irp);
    HOST_CHECK(!Supplies());
    CheckFirmwareSettings();
    Remove();

    /* Another phone has another port */
    Boot();
    OtherPhone = TRUE;
    Plug(FALSE);
    SetPort(PortDock);
    Start();
    Pass(20);
    HOST_CHECK(!BoostStarts);
    Remove();
}

static VOID TestShutdown(VOID)
{
    PIRP Irp;

    Boot();
    /* A system that crashed left the input off */
    Model[BlockUsb].Register[0x40] = 1;
    Start();
    HOST_CHECK(!Model[BlockUsb].Register[0x40]);
    Set(3800, 60, 128, 0);
    Pass(20);
    HOST_CHECK(!Charges());
    Irp = HostAllocateIrp(2);
    HOST_CHECK(Send(Irp, IRP_MJ_SHUTDOWN, 0) == STATUS_SUCCESS);
    free(Irp);
    CheckFirmwareSettings();
    HOST_CHECK(!WatcherLives);
    Query();
    Remove();
}

static VOID TestThermalZone(VOID)
{
    ACPI_THERMAL_INFORMATION_EX Information;
    PIRP Irp, Waiting;
    ULONG Temperature;

    Boot();
    Start();
    Set(3800, 68, 128, 0);
    Irp = HostAllocateIrp(2);
    memset(&Information, 0, sizeof(Information));
    Irp->AssociatedIrp.SystemBuffer = &Information;
    IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode = IOCTL_THERMAL_QUERY_INFORMATION;
    IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.InputBufferLength = sizeof(ULONG);
    IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength = sizeof(Information);
    HOST_CHECK(Send(Irp, IRP_MJ_DEVICE_CONTROL, 0) == STATUS_SUCCESS && Irp->IoStatus.Information == sizeof(Information));
    HOST_CHECK(Information.CriticalTripPoint == 3412 && Information.CurrentTemperature >= 3412 && Information.ThermalStamp);
    HOST_CHECK(Information.PollingPeriod == 10000 && Information.PassiveTripPoint == MAXULONG);
    free(Irp);

    Irp = HostAllocateIrp(2);
    Irp->AssociatedIrp.SystemBuffer = &Temperature;
    IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode = IOCTL_THERMAL_READ_TEMPERATURE;
    IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength = sizeof(Temperature);
    HOST_CHECK(Send(Irp, IRP_MJ_DEVICE_CONTROL, 0) == STATUS_SUCCESS && Temperature == Information.CurrentTemperature);
    free(Irp);

    /* The next query waits for a change of the trip points, which never comes */
    Waiting = HostAllocateIrp(2);
    Waiting->AssociatedIrp.SystemBuffer = &Information;
    IoGetCurrentIrpStackLocation(Waiting)->Parameters.DeviceIoControl.IoControlCode = IOCTL_THERMAL_QUERY_INFORMATION;
    IoGetCurrentIrpStackLocation(Waiting)->Parameters.DeviceIoControl.InputBufferLength = sizeof(ULONG);
    IoGetCurrentIrpStackLocation(Waiting)->Parameters.DeviceIoControl.OutputBufferLength = sizeof(Information);
    HOST_CHECK(Send(Waiting, IRP_MJ_DEVICE_CONTROL, 0) == STATUS_PENDING && !IsListEmpty(&Ext->ThermalList));
    Remove();
    HOST_CHECK(Waiting->IoStatus.Status == STATUS_DEVICE_REMOVED);
    free(Waiting);
}

int main(void)
{
    static DRIVER_OBJECT PdoDriver;
    static UNICODE_STRING Path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\qcombatt");
    ULONG Index;

    for (Index = 0; Index <= IRP_MJ_MAXIMUM_FUNCTION; ++Index)
        PdoDriver.MajorFunction[Index] = PdoDispatch;
    HOST_CHECK(NT_SUCCESS(IoCreateDevice(&PdoDriver, 0, NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &Pdo)));
    Driver.DriverExtension = &DriverExtension;
    HOST_CHECK(DriverEntry(&Driver, &Path) == STATUS_SUCCESS);
    TestReport();
    TestHistory();
    TestBadReads();
    TestLostCommands();
    TestInterrupts();
    TestRefusals();
    TestRequests();
    TestEmpty();
    TestChargeTable();
    TestDefender();
    TestDock();
    TestShutdown();
    TestThermalZone();
    Driver.DriverUnload(&Driver);
    HOST_CHECK(HostPoolAllocations - HostPoolFrees == 1);
    return HOST_CHECK_DONE();
}
