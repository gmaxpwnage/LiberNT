/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Qualcomm button driver against a model of the SPMI arbiter and the power chips behind it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>

static ULONG ModelRead(volatile ULONG *Register);
static VOID ModelWrite(volatile ULONG *Register, ULONG Value);
#define READ_REGISTER_ULONG(r) ModelRead(r)
#define WRITE_REGISTER_ULONG(r, v) ModelWrite(r, v)
#include "sdk/lib/drivers/qcomspmi/qcomspmi.c"
#undef NDEBUG
#include "drivers/input/qcombtn/qcombtn.c"
#include <hostrt.h>

#define CORE    0xc440000
#define CHANNELS 0xc600000
#define OBSERVER 0xe600000
#define CONFIG  0xc40a000
#define PON_CHANNEL 7
#define PIN_CHANNEL 146
#define PON_BLOCK 0x008
#define PIN_BLOCK 0x2c6

enum { POWER, DOWN, UP, BUTTONS };

typedef struct _MODEL_BLOCK
{
    ULONG Channel, Number;
    UCHAR Register[256];
    ULONG Accumulate, Status, WriteData, ReadData, WriteStatus, ReadStatus;
} MODEL_BLOCK;

static MODEL_BLOCK Model[2];
static ULONG Version, Owner[ARB_MAX_CHANNELS], Map[ARB_MAX_CHANNELS];
static ULONG Accesses, FlipAt, FlipButton, Dead, Mappings, InInterrupt, Interrupts;
static BOOLEAN Held[BUTTONS];
static struct { PUCHAR Va; ULONG64 Base; SIZE_T Size; } Mapped[16];

static PKSERVICE_ROUTINE Routine;
static PVOID RoutineContext;
static BOOLEAN InterfaceOn, FailConnect;
static ULONG Makes[BUTTONS], Breaks[BUTTONS];

static DRIVER_OBJECT Driver;
static DRIVER_EXTENSION DriverExtension;
static PDEVICE_OBJECT Pdo, Fdo;
static PQCOMBTN_EXTENSION Ext;

static UCHAR Blob[4096];
static ULONG BlobLength;
static CHAR Strings[512];
static ULONG StringsLength;
static PCSTR PonStatus, PinStatus;

static VOID Interrupt(VOID)
{
    ULONG Loops;

    if (InInterrupt || !Routine)
        return;
    InInterrupt = 1;
    for (Loops = 0; (Model[0].Accumulate && Model[0].Status) || (Model[1].Accumulate && Model[1].Status); ++Loops)
    {
        if (Loops == 8)
            HostFail("the interrupt line stays active");
        Interrupts++;
        if (!Routine((PKINTERRUPT)1, RoutineContext))
            HostFail("an interrupt was not claimed");
    }
    InInterrupt = 0;
}

/* The chip reports a change once per latch, and the arbiter drops what arrives while the channel is off */
static VOID Raise(MODEL_BLOCK *Block, UCHAR Bit)
{
    if (!(Block->Register[0x15] & Bit) || (Block->Register[0x18] & Bit))
        return;
    Block->Register[0x18] |= Bit;
    if (Block->Accumulate)
        Block->Status |= Bit;
}

static VOID SetButton(ULONG Button, BOOLEAN Pressed)
{
    MODEL_BLOCK *Block = &Model[Button == UP];
    UCHAR Bit = Button == DOWN ? 2 : 1;
    BOOLEAN High = Button == UP ? !Pressed : Pressed;

    if (Held[Button] == Pressed)
        return;
    Held[Button] = Pressed;
    Block->Register[0x10] = High ? Block->Register[0x10] | Bit : Block->Register[0x10] & ~Bit;
    if ((Block->Register[0x11] & Bit) && (Block->Register[High ? 0x12 : 0x13] & Bit))
        Raise(Block, Bit);
    Interrupt();
}

static VOID Access(VOID)
{
    if (++Accesses == FlipAt)
        SetButton(FlipButton, !Held[FlipButton]);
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
    ULONG Index;

    for (Index = 0; Index < 2; ++Index)
        if (Model[Index].Channel == Number)
            return &Model[Index];
    HostFail("access to channel %u of another processor", (ULONG)Number);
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
            case 0x100: Value = Block->Accumulate; break;
            case 0x104: Value = Block->Status; break;
            default: HostFail("read of channel register %x", (ULONG)(Address & 0xFFFF));
        }
    }
    if (!InInterrupt)
        Access();
    return Value;
}

static VOID ChipWrite(MODEL_BLOCK *Block, UCHAR Register, UCHAR Value)
{
    switch (Register)
    {
        case 0x11: case 0x12: case 0x13: Block->Register[Register] = Value; break;
        case 0x14: Block->Register[0x18] &= ~Value; break;
        case 0x15: Block->Register[0x15] |= Value; break;
        case 0x16: Block->Register[0x15] &= ~Value; break;
        default: HostFail("write of chip register %x", Register);
    }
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
            if ((Value >> 27) != 1 || (Value & 0xF) || InInterrupt)
                HostFail("bad read command %x", Value);
            Block->ReadStatus = Dead ? (Dead == 1 ? 0 : 3) : 1;
            Block->ReadData = Block->Register[(Value >> 4) & 0xFF];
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
                Block->WriteStatus = Dead ? (Dead == 1 ? 0 : 3) : 1;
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
    (void)Lock; (void)Irql; (void)SynchronizeIrql; (void)Share; (void)Affinity; (void)Save;
    HOST_CHECK(Vector == 513 && Mode == LevelSensitive);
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
    if (Ext->InterruptDpc.DpcData)
        HostRunDpc(&Ext->InterruptDpc);
    if (Ext->DebounceDpc.DpcData)
        HostRunDpc(&Ext->DebounceDpc);
    if (Ext->RepeatDpc.DpcData)
        HostRunDpc(&Ext->RepeatDpc);
}

NTSTATUS IoRegisterDeviceInterface(PDEVICE_OBJECT Device, const GUID *Class, PUNICODE_STRING Reference, PUNICODE_STRING Link)
{
    (void)Reference;
    HOST_CHECK(Device == Pdo && !memcmp(Class, &GUID_DEVICE_SYS_BUTTON, sizeof(GUID)));
    Link->Buffer = ExAllocatePoolWithTag(PagedPool, 4, 'tseT');
    Link->Length = 2;
    Link->MaximumLength = 4;
    return STATUS_SUCCESS;
}

NTSTATUS IoSetDeviceInterfaceState(PUNICODE_STRING Link, BOOLEAN Enable)
{
    HOST_CHECK(Link->Buffer != NULL);
    InterfaceOn = Enable;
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

static VOID Key(PCSTR Name, PCSTR Compatible, ULONG Code)
{
    Node(Name);
    Property("compatible", Compatible, (ULONG)strlen(Compatible) + 1);
    if (Code)
        Numbers("linux,code", Code);
    Property("status", PonStatus, (ULONG)strlen(PonStatus) + 1);
    EndNode();
}

static VOID BuildTree(VOID)
{
    ULONG Header[10], Index, StructureEnd;

    memset(Blob, 0, sizeof(Blob));
    StringsLength = 0;
    BlobLength = 56;
    Node("");
    Numbers("#address-cells", 1);
    Numbers("#size-cells", 1);
    Node("gpio-keys");
    Text("compatible", "gpio-keys");
    Property("status", PinStatus, (ULONG)strlen(PinStatus) + 1);
    Node("other-chip");
    Numbers("linux,code", 115);
    Numbers("gpios", 6, 7, 1);
    EndNode();
    Node("key-vol-up");
    Numbers("linux,code", 115);
    Numbers("gpios", 5, 7, 1);
    EndNode();
    EndNode();
    Node("pinctrl");
    Text("compatible", "qcom,sdm670-tlmm");
    Numbers("phandle", 6);
    EndNode();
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
    Node("pon@800");
    Text("compatible", "qcom,pm8998-pon");
    Numbers("reg", 0x800);
    Key("pwrkey", "qcom,pm8941-pwrkey", 0);
    Key("resin", "qcom,pm8941-resin", 114);
    EndNode();
    EndNode();
    Node("pmic@2");
    Numbers("reg", 2, 0);
    Numbers("#address-cells", 1);
    Numbers("#size-cells", 0);
    Node("gpio@c000");
    Text("compatible", "qcom,pm660l-gpio\0qcom,spmi-gpio");
    Numbers("reg", 0xc000);
    Numbers("phandle", 5);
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

NTSTATUS NTAPI FdtDriverOpen(PDEVICE_OBJECT Device, PFDT_DRIVER_TREE Tree)
{
    HOST_CHECK(Device == Pdo);
    BuildTree();
    memset(Tree, 0, sizeof(*Tree));
    if (!FdtOpen(Blob, sizeof(Blob), &Tree->Fdt))
        HostFail("the test's device tree is not valid");
    for (Tree->Node = FdtFirstChild(&Tree->Fdt, FdtRootNode(&Tree->Fdt)); Tree->Node != FDT_NO_NODE;
         Tree->Node = FdtNextSibling(&Tree->Fdt, Tree->Node))
    {
        ULONG Length;
        const VOID *Value = FdtGetProperty(&Tree->Fdt, Tree->Node, "compatible", &Length);
        if (Value && FdtStringListContains(Value, Length, "qcom,spmi-pmic-arb"))
            return STATUS_SUCCESS;
    }
    HostFail("no arbiter in the test's device tree");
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

static VOID NTAPI ClassService(PDEVICE_OBJECT Device, PKEYBOARD_INPUT_DATA First, PKEYBOARD_INPUT_DATA End, PULONG Consumed)
{
    ULONG Button = First->MakeCode == 0x30 ? UP : DOWN;

    HOST_CHECK(Device == Fdo && End == First + 1);
    HOST_CHECK(First->MakeCode == 0x30 || First->MakeCode == 0x2E);
    HOST_CHECK((First->Flags & ~KEY_BREAK) == KEY_E0);
    if (First->Flags & KEY_BREAK)
        Breaks[Button]++;
    else
        Makes[Button]++;
    *Consumed = 1;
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
    List->List[0].PartialResourceList.PartialDescriptors[0].u.Interrupt.Vector = 513;
    List->List[0].PartialResourceList.PartialDescriptors[0].u.Interrupt.Level = 5;
    IoGetCurrentIrpStackLocation(Irp)->Parameters.StartDevice.AllocatedResourcesTranslated = List;
    Status = Send(Irp, IRP_MJ_PNP, Minor);
    free(Irp);
    return Status;
}

static PIRP NewControl(ULONG Code, PVOID Buffer, ULONG In, ULONG Out)
{
    PIRP Irp = HostAllocateIrp(2);
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    Irp->AssociatedIrp.SystemBuffer = Buffer;
    Stack->Parameters.DeviceIoControl.IoControlCode = Code;
    Stack->Parameters.DeviceIoControl.InputBufferLength = In;
    Stack->Parameters.DeviceIoControl.OutputBufferLength = Out;
    return Irp;
}

static NTSTATUS Control(UCHAR Major, ULONG Code, PVOID Buffer, ULONG In, ULONG Out)
{
    PIRP Irp = NewControl(Code, Buffer, In, Out);
    NTSTATUS Status;

    if (Code == IOCTL_INTERNAL_KEYBOARD_CONNECT)
        IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.Type3InputBuffer = Buffer;
    Status = Send(Irp, Major, 0);
    HOST_CHECK(Status != STATUS_PENDING);
    free(Irp);
    return Status;
}

static ULONG TakePowerEvents(VOID)
{
    ULONG Events = 0;
    PIRP Irp = NewControl(IOCTL_GET_SYS_BUTTON_EVENT, &Events, 0, sizeof(ULONG));

    if (Send(Irp, IRP_MJ_DEVICE_CONTROL, 0) == STATUS_PENDING)
    {
        HOST_CHECK(IoCancelIrp(Irp));
        HOST_CHECK(Irp->IoStatus.Status == STATUS_CANCELLED);
    }
    HOST_CHECK(!Ext->ButtonIrp);
    free(Irp);
    return Events;
}

static VOID Settle(VOID)
{
    ULONG Loops;

    for (Loops = 0; ; ++Loops)
    {
        if (Loops == 4 * QCOMBTN_MAX_FAILURES)
            HostFail("the driver does not come to rest");
        if (Ext->InterruptDpc.DpcData)
            HostRunDpc(&Ext->InterruptDpc);
        else if (Ext->DebounceDpc.DpcData)
            HostRunDpc(&Ext->DebounceDpc);
        else if (HostTimerSet(&Ext->DebounceTimer))
            HostExpireTimer(&Ext->DebounceTimer);
        else
            break;
    }
}

static VOID Boot(VOID)
{
    CONNECT_DATA Class = { 0 };

    memset(Model, 0, sizeof(Model));
    Model[0].Channel = PON_CHANNEL;
    Model[0].Number = PON_BLOCK;
    Model[1].Channel = PIN_CHANNEL;
    Model[1].Number = PIN_BLOCK;
    Model[1].Register[0x10] = 1;
    memset(Held, 0, sizeof(Held));
    memset(Makes, 0, sizeof(Makes));
    memset(Breaks, 0, sizeof(Breaks));
    memset(Map, 0, sizeof(Map));
    Map[PON_CHANNEL] = Map[PON_CHANNEL + 1] = Map[PON_CHANNEL - 1] = (PON_BLOCK << 8) | (1 << 24);
    Map[PIN_CHANNEL] = (PIN_BLOCK << 8) | (1 << 24);
    memset(Owner, 0, sizeof(Owner));
    Owner[PON_CHANNEL - 1] = 4;
    Owner[PON_CHANNEL + 1] = 1;
    Version = 0x50000000;
    PonStatus = PinStatus = "okay";
    Dead = FlipAt = Accesses = Interrupts = 0;
    FailConnect = FALSE;

    HOST_CHECK(NT_SUCCESS(Driver.DriverExtension->AddDevice(&Driver, Pdo)));
    Fdo = Driver.DeviceObject;
    Ext = Fdo->DeviceExtension;
    HOST_CHECK(!(Fdo->Flags & DO_DEVICE_INITIALIZING));
    Class.ClassDeviceObject = Fdo;
    Class.ClassService = ClassService;
    HOST_CHECK(Control(IRP_MJ_INTERNAL_DEVICE_CONTROL, IOCTL_INTERNAL_KEYBOARD_CONNECT, &Class, sizeof(Class), 0) == STATUS_SUCCESS);
    HOST_CHECK(Control(IRP_MJ_INTERNAL_DEVICE_CONTROL, IOCTL_INTERNAL_KEYBOARD_CONNECT, &Class, sizeof(Class), 0) == STATUS_SHARING_VIOLATION);
}

static VOID Remove(VOID)
{
    HOST_CHECK(Pnp(IRP_MN_REMOVE_DEVICE) == STATUS_SUCCESS);
    HOST_CHECK(!Routine && !Mappings && !InterfaceOn && !Driver.DeviceObject);
    HOST_CHECK(!Model[0].Accumulate && !Model[1].Accumulate);
    if (!Dead)
        HOST_CHECK(!Model[0].Register[0x15] && !Model[1].Register[0x15]);
}

static VOID Start(VOID)
{
    Boot();
    HOST_CHECK(Pnp(IRP_MN_START_DEVICE) == STATUS_SUCCESS);
    HOST_CHECK(InterfaceOn && Mappings == 4 && Ext->KeyCount == 3 && Ext->BlockCount == 2);
    HOST_CHECK(Model[0].Register[0x15] == 3 && Model[1].Register[0x15] == 1);
}

static VOID TestKeys(VOID)
{
    ULONG Button, Repeat;

    Start();
    Settle();
    HOST_CHECK(!Interrupts && !Makes[UP] && !Makes[DOWN] && !TakePowerEvents());
    for (Button = DOWN; Button <= UP; ++Button)
    {
        SetButton(Button, TRUE);
        HOST_CHECK(!Makes[Button]);
        Settle();
        HOST_CHECK(Makes[Button] == 1 && !Breaks[Button]);
        HOST_CHECK(Ext->RepeatTimer.DueTime.QuadPart == (ULONGLONG)-2500000LL);
        for (Repeat = 2; Repeat < 6; ++Repeat)
        {
            HostExpireTimer(&Ext->RepeatTimer);
            HostRunDpc(&Ext->RepeatDpc);
            HOST_CHECK(Makes[Button] == Repeat);
            HOST_CHECK(Ext->RepeatTimer.DueTime.QuadPart == (ULONGLONG)-333333LL);
        }
        SetButton(Button, FALSE);
        Settle();
        HOST_CHECK(Breaks[Button] == 1 && !HostTimerSet(&Ext->RepeatTimer));
    }
    HOST_CHECK(Interrupts == 4 && Makes[UP] == 5 && Makes[DOWN] == 5 && !TakePowerEvents());

    SetButton(UP, TRUE);
    SetButton(DOWN, TRUE);
    Settle();
    SetButton(UP, FALSE);
    Settle();
    HOST_CHECK(Makes[UP] == 6 && Breaks[UP] == 2 && Makes[DOWN] == 6 && Breaks[DOWN] == 1);

    /* A bounce that ends where it began is no key press */
    SetButton(UP, TRUE);
    SetButton(UP, FALSE);
    Settle();
    HOST_CHECK(Makes[UP] == 6 && Breaks[UP] == 2);
    Remove();
}

static VOID TestPower(VOID)
{
    ULONG Events = 0;
    PIRP Irp;

    Start();
    HOST_CHECK(Control(IRP_MJ_DEVICE_CONTROL, IOCTL_GET_SYS_BUTTON_CAPS, &Events, 0, 2) == STATUS_BUFFER_TOO_SMALL);
    HOST_CHECK(Control(IRP_MJ_DEVICE_CONTROL, IOCTL_GET_SYS_BUTTON_CAPS, &Events, 0, 4) == STATUS_SUCCESS);
    HOST_CHECK(Events == SYS_BUTTON_POWER);

    Events = 0;
    Irp = NewControl(IOCTL_GET_SYS_BUTTON_EVENT, &Events, 0, sizeof(ULONG));
    HOST_CHECK(Send(Irp, IRP_MJ_DEVICE_CONTROL, 0) == STATUS_PENDING);
    HOST_CHECK(Control(IRP_MJ_DEVICE_CONTROL, IOCTL_GET_SYS_BUTTON_EVENT, &Events, 0, 4) == STATUS_DEVICE_BUSY);
    SetButton(POWER, TRUE);
    Settle();
    HOST_CHECK(Irp->IoStatus.Status == STATUS_SUCCESS && Irp->IoStatus.Information == 4 && Events == SYS_BUTTON_POWER);
    free(Irp);
    SetButton(POWER, FALSE);
    Settle();
    HOST_CHECK(!TakePowerEvents());
    SetButton(POWER, TRUE);
    Settle();
    HOST_CHECK(TakePowerEvents() == SYS_BUTTON_POWER);
    HOST_CHECK(!TakePowerEvents());
    HOST_CHECK(!Makes[UP] && !Makes[DOWN] && !HostTimerSet(&Ext->RepeatTimer));

    Irp = NewControl(IOCTL_GET_SYS_BUTTON_EVENT, &Events, 0, sizeof(ULONG));
    HOST_CHECK(Send(Irp, IRP_MJ_DEVICE_CONTROL, 0) == STATUS_PENDING);
    Remove();
    HOST_CHECK(Irp->IoStatus.Status == STATUS_DELETE_PENDING);
    free(Irp);
}

static VOID TestHeldAtStart(VOID)
{
    Boot();
    SetButton(POWER, TRUE);
    SetButton(UP, TRUE);
    HOST_CHECK(Pnp(IRP_MN_START_DEVICE) == STATUS_SUCCESS);
    Settle();
    HOST_CHECK(!TakePowerEvents() && !Makes[UP]);
    SetButton(POWER, FALSE);
    Settle();
    SetButton(POWER, TRUE);
    Settle();
    HOST_CHECK(TakePowerEvents() == SYS_BUTTON_POWER);
    Remove();
}

/* A button changes at every point of the driver's work in turn, and the driver still ends in the button's state */
static VOID TestRaces(VOID)
{
    ULONG Button, First, At, Tried = 0;
    BOOLEAN Done, Starting;

    for (Starting = FALSE; Starting <= TRUE; ++Starting)
    for (First = 0; First < BUTTONS; ++First)
    for (Button = 0; Button < BUTTONS; ++Button)
    {
        for (At = 1, Done = FALSE; !Done; ++At)
        {
            if (Starting)
            {
                Boot();
                FlipButton = Button;
                FlipAt = At;
                HOST_CHECK(Pnp(IRP_MN_START_DEVICE) == STATUS_SUCCESS);
            }
            else
            {
                Start();
                Settle();
                FlipButton = Button;
                FlipAt = Accesses + At;
                SetButton(First, TRUE);
            }
            Settle();
            Done = Accesses < FlipAt;
            FlipAt = 0;
            HOST_CHECK_MSG(Ext->Keys[0].Pressed == Held[POWER] && Ext->Keys[1].Pressed == Held[DOWN] &&
                           Ext->Keys[2].Pressed == Held[UP], "start %u, %u then %u at %u", Starting, First, Button, At);
            SetButton(Button, !Held[Button]);
            Settle();
            HOST_CHECK_MSG(Ext->Keys[Button].Pressed == Held[Button], "lost: start %u, %u then %u at %u",
                           Starting, First, Button, At);
            Tried++;
            Remove();
        }
    }
    HOST_CHECK(Tried > 200);
}

static VOID TestRefusals(VOID)
{
    ULONG Case;

    for (Case = 0; Case < 7; ++Case)
    {
        Boot();
        switch (Case)
        {
            case 0: Version = 0x70000000; break;
            case 1: Owner[PIN_CHANNEL] = 2; break;
            case 2: Map[PON_CHANNEL] &= ~(1u << 24); break;
            case 3: PonStatus = PinStatus = "disabled"; break;
            case 4: FailConnect = TRUE; break;
            case 5: Dead = 1; break;
            case 6: Dead = 2; break;
        }
        HOST_CHECK_MSG(!NT_SUCCESS(Pnp(IRP_MN_START_DEVICE)), "case %u", Case);
        HOST_CHECK(!Routine && !Mappings && !InterfaceOn && !Ext->Started);
        Remove();
    }

    Boot();
    PonStatus = "disabled";
    HOST_CHECK(Pnp(IRP_MN_START_DEVICE) == STATUS_SUCCESS);
    HOST_CHECK(Ext->KeyCount == 1 && !InterfaceOn);
    Settle();
    SetButton(UP, TRUE);
    Settle();
    HOST_CHECK(Makes[UP] == 1);
    Remove();
}

static VOID TestFailuresAndRestart(VOID)
{
    Start();
    Settle();
    Dead = 2;
    SetButton(UP, TRUE);
    Settle();
    HOST_CHECK(Ext->Failures == QCOMBTN_MAX_FAILURES && !Makes[UP]);
    Remove();

    Start();
    Settle();
    SetButton(DOWN, TRUE);
    Settle();
    HOST_CHECK(HostTimerSet(&Ext->RepeatTimer));
    HOST_CHECK(Pnp(IRP_MN_STOP_DEVICE) == STATUS_SUCCESS);
    HOST_CHECK(!Mappings && !HostTimerSet(&Ext->RepeatTimer) && !HostTimerSet(&Ext->DebounceTimer));
    SetButton(DOWN, FALSE);
    HOST_CHECK(Pnp(IRP_MN_START_DEVICE) == STATUS_SUCCESS);
    Settle();
    HOST_CHECK(Ext->KeyCount == 3);
    SetButton(DOWN, TRUE);
    Settle();
    HOST_CHECK(Makes[DOWN] == 2);
    HOST_CHECK(Pnp(IRP_MN_SURPRISE_REMOVAL) == STATUS_SUCCESS);
    Remove();
}

int main(void)
{
    static DRIVER_OBJECT PdoDriver;
    ULONG Index;

    for (Index = 0; Index <= IRP_MJ_MAXIMUM_FUNCTION; ++Index)
        PdoDriver.MajorFunction[Index] = PdoDispatch;
    HOST_CHECK(NT_SUCCESS(IoCreateDevice(&PdoDriver, 0, NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &Pdo)));
    Driver.DriverExtension = &DriverExtension;
    HOST_CHECK(DriverEntry(&Driver, NULL) == STATUS_SUCCESS);
    TestKeys();
    TestPower();
    TestHeldAtStart();
    TestRaces();
    TestRefusals();
    TestFailuresAndRestart();
    HOST_CHECK(HostPoolAllocations - HostPoolFrees == 1);
    return HOST_CHECK_DONE();
}
