/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The flash driver against a model of its registers, with the camera's torch control as a second user
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <initguid.h>
#include "drivers/multimedia/qcomcam/torch.c"
#undef NDEBUG
#undef LED_TYPE
#include "drivers/multimedia/qcomflash/led.c"
#undef NDEBUG
#include "drivers/multimedia/qcomflash/lamp.c"
#include <hostrt.h>

#define NO_FAILURE  MAXULONG

static UCHAR Chip[256];
static ULONG Writes, FailWrite = NO_FAILURE;
static UCHAR ShortWhenLit;
static BOOLEAN DeadBus;

static FLASH_STATE State;
static ULONG Lost, Available;
static BOOLEAN NoFlash;
static ULONG References;

static CAM_UNIT Units[2];
static CAM_CAMERA Rear, Front;
static KSFILTERFACTORY RearFactory, FrontFactory;
static KSFILTER First, Second, FrontFilter;
static PKSFILTER Asked;
static FILE_OBJECT CameraFile;
static DEVICE_OBJECT FlashDevice;
static ULONG Sent;

static UCHAR Blob[2048], Strings[256];
static ULONG BlobLength, StringsLength;

/* The model fails as soon as a register sequence could light more than the tree allows */
static VOID CheckLight(VOID)
{
    ULONG Channel;

    if (!(Chip[0x46] & 0x80) || !(Chip[0x4C] & 7))
        return;
    HOST_CHECK(Chip[0x4C] == 3);
    for (Channel = 0; Channel < 2; ++Channel)
    {
        HOST_CHECK(((Chip[0x47] >> (Channel * 2)) & 3) == 3);
        HOST_CHECK((Chip[0x43 + Channel] & 0x7F) <= 49);
        HOST_CHECK(Chip[0x40 + Channel] == 0);
        HOST_CHECK(Chip[0x49 + Channel] == 1);
    }
    HOST_CHECK(Chip[0x76] == 7);
    Chip[0x08] = ShortWhenLit;
}

static BOOLEAN Lit(VOID)
{
    return (Chip[0x46] & 0x80) && (Chip[0x4C] & 7);
}

NTSTATUS QcomSpmiRead(const QCOM_SPMI_BLOCK *Block, UCHAR Register, PVOID Data, ULONG Length)
{
    HOST_CHECK(Block == &State.Led.Block);
    HOST_CHECK(KeGetCurrentIrql() <= APC_LEVEL);
    if (DeadBus)
        return STATUS_IO_TIMEOUT;
    memcpy(Data, Chip + Register, Length);
    return STATUS_SUCCESS;
}

NTSTATUS QcomSpmiWrite(const QCOM_SPMI_BLOCK *Block, UCHAR Register, UCHAR Value)
{
    HOST_CHECK(Block == &State.Led.Block);
    if (DeadBus || Writes++ == FailWrite)
        return STATUS_IO_TIMEOUT;
    switch (Register)
    {
        case 0x40: case 0x41: case 0x43: case 0x44: case 0x46: case 0x47: case 0x49: case 0x4A: case 0x4C: case 0x76: case 0xEA: case 0xEC:
            break;
        default:
            HostFail("write of register %x", Register);
    }
    Chip[Register] = Value;
    CheckLight();
    return STATUS_SUCCESS;
}

NTSTATUS QcomSpmiSetBits(const QCOM_SPMI_BLOCK *Block, UCHAR Register, UCHAR Bits)
{
    return QcomSpmiWrite(Block, Register, Chip[Register] | Bits);
}

VOID FlashNotify(PFLASH_STATE Which, const GUID *Event)
{
    HOST_CHECK(Which == &State);
    if (IsEqualGUID(Event, &GUID_LAMP_RESOURCES_LOST))
        ++Lost;
    else if (IsEqualGUID(Event, &GUID_LAMP_RESOURCES_AVAILABLE))
        ++Available;
    else
        HostFail("unknown event");
}

/* What the flash driver's device does for the camera driver */
NTSTATUS IoGetDeviceInterfaces(const GUID *Guid, PDEVICE_OBJECT Device, ULONG Flags, PWSTR *Links)
{
    static const WCHAR Link[] = L"\\??\\FDT#flash\\camera\0";

    HOST_CHECK(IsEqualGUID(Guid, &GUID_DEVINTERFACE_QCOM_CAMERA_FLASH) && !Device && !Flags);
    *Links = ExAllocatePoolZero(PagedPool, sizeof(Link), 'tseT');
    if (!NoFlash)
        memcpy(*Links, Link, sizeof(Link));
    return STATUS_SUCCESS;
}

NTSTATUS IoGetDeviceObjectPointer(PUNICODE_STRING Name, ACCESS_MASK Access, PFILE_OBJECT *File, PDEVICE_OBJECT *Device)
{
    NTSTATUS Status = FlashOpenCamera(&State, &CameraFile);

    (void)Access;
    HOST_CHECK(Name->Length == 20 * sizeof(WCHAR));
    if (!NT_SUCCESS(Status))
        return Status;
    ++References;
    *File = &CameraFile;
    *Device = &FlashDevice;
    return STATUS_SUCCESS;
}

LONG_PTR ObfDereferenceObject(PVOID Object)
{
    HOST_CHECK(Object == &CameraFile && References == 1);
    --References;
    FlashCloseCamera(&State, &CameraFile);
    return 0;
}

PIRP IoBuildDeviceIoControlRequest(ULONG Code, PDEVICE_OBJECT Device, PVOID Input, ULONG InputLength, PVOID Output, ULONG OutputLength, BOOLEAN Internal, PKEVENT Event, PIO_STATUS_BLOCK Block)
{
    PIRP Irp = HostAllocateIrp(3);
    PIO_STACK_LOCATION Stack = IoGetNextIrpStackLocation(Irp);

    (void)Event; (void)Block;
    HOST_CHECK(Device == &FlashDevice && Internal && !Output && !OutputLength);
    HOST_CHECK(InputLength == sizeof(QCOM_FLASH_TORCH));
    Stack->Parameters.DeviceIoControl.IoControlCode = Code;
    Irp->AssociatedIrp.SystemBuffer = Input;
    return Irp;
}

NTSTATUS IofCallDriver(PDEVICE_OBJECT Device, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetNextIrpStackLocation(Irp);
    NTSTATUS Status;

    HOST_CHECK(Device == &FlashDevice);
    HOST_CHECK(Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_QCOM_FLASH_SET_TORCH);
    ++Sent;
    Status = FlashSetTorch(&State, Stack->FileObject, Irp->AssociatedIrp.SystemBuffer);
    free(Irp);
    return Status;
}

PKSFILTER KsGetFilterFromIrp(PIRP Irp)
{
    (void)Irp;
    return Asked;
}

PVOID KsGetParent(PVOID Filter)
{
    return Filter == &FrontFilter ? &FrontFactory : &RearFactory;
}

PVOID CamAllocateInBag(KSOBJECT_BAG Bag, SIZE_T Size)
{
    (void)Bag;
    return calloc(1, Size);
}

static VOID Put(ULONG Value)
{
    Value = RtlUlongByteSwap(Value);
    memcpy(Blob + BlobLength, &Value, 4);
    BlobLength += 4;
}

static VOID Property(PCSTR Name, ULONG Count, ULONG A, ULONG B, ULONG C, ULONG D)
{
    ULONG Values[4] = { A, B, C, D }, Index;

    Put(3);
    Put(Count * 4);
    Put(StringsLength);
    strcpy((PSTR)Strings + StringsLength, Name);
    StringsLength += (ULONG)strlen(Name) + 1;
    for (Index = 0; Index < Count; ++Index)
        Put(Values[Index]);
}

static VOID Begin(PCSTR Name)
{
    Put(1);
    strcpy((PSTR)Blob + BlobLength, Name);
    BlobLength = (BlobLength + (ULONG)strlen(Name) + 4) & ~3u;
}

/* Channels: how many sources, and which; a limit of zero leaves the property out */
static NTSTATUS Describe(ULONG Chip32, ULONG Base, ULONG Count, ULONG A, ULONG B, ULONG C, ULONG D, ULONG Limit, FLASH_LED *Led, PULONG Block)
{
    FDT_DRIVER_TREE Tree;
    ULONG End, Header[10], Index;

    memset(&Tree, 0, sizeof(Tree));
    memset(Blob, 0, sizeof(Blob));
    memset(Strings, 0, sizeof(Strings));
    StringsLength = 0;
    BlobLength = 56;
    Begin("");
    Begin("pmic@3");
    Property("reg", 2, Chip32, 0, 0, 0);
    Begin("led-controller@d300");
    Property("reg", 1, Base, 0, 0, 0);
    Begin("led-0");
    if (Count)
        Property("led-sources", Count, A, B, C, D);
    if (Limit)
        Property("led-max-microamp", 1, Limit, 0, 0, 0);
    Put(2); Put(2); Put(2); Put(2); Put(9);
    End = BlobLength;
    memcpy(Blob + BlobLength, Strings, StringsLength);
    BlobLength += StringsLength;
    Header[0] = 0xd00dfeed; Header[1] = BlobLength; Header[2] = 56; Header[3] = End; Header[4] = 40;
    Header[5] = 17; Header[6] = 16; Header[7] = 0; Header[8] = StringsLength; Header[9] = End - 56;
    for (Index = 0; Index < 10; ++Index)
        Header[Index] = RtlUlongByteSwap(Header[Index]);
    memcpy(Blob, Header, sizeof(Header));
    if (!FdtOpen(Blob, sizeof(Blob), &Tree.Fdt))
        HostFail("the test's tree is bad");
    Tree.Node = FdtFirstChild(&Tree.Fdt, FdtFirstChild(&Tree.Fdt, FdtRootNode(&Tree.Fdt)));
    return FlashLedDescribe(&Tree, Led, Block);
}

static VOID TestDescribe(VOID)
{
    FLASH_LED Led;
    ULONG Block;

    HOST_CHECK(Describe(3, 0xd300, 2, 1, 2, 0, 0, 500000, &Led, &Block) == STATUS_SUCCESS);
    HOST_CHECK(Block == 0x3d3 && Led.Channels == 3 && Led.TopCode == 49);
    HOST_CHECK(Describe(3, 0xd300, 1, 3, 0, 0, 0, 9000000, &Led, &Block) == STATUS_SUCCESS);
    HOST_CHECK(Led.Channels == 4 && Led.TopCode == 99);
    HOST_CHECK(Describe(3, 0xd300, 1, 1, 0, 0, 0, 5000, &Led, &Block) == STATUS_SUCCESS && Led.TopCode == 0);
    HOST_CHECK(Describe(3, 0xd300, 2, 1, 2, 0, 0, 9999, &Led, &Block) == STATUS_DEVICE_CONFIGURATION_ERROR);
    HOST_CHECK(Describe(3, 0xd300, 2, 1, 2, 0, 0, 0, &Led, &Block) == STATUS_DEVICE_CONFIGURATION_ERROR);
    HOST_CHECK(Describe(3, 0xd300, 0, 0, 0, 0, 0, 500000, &Led, &Block) == STATUS_DEVICE_CONFIGURATION_ERROR);
    HOST_CHECK(Describe(3, 0xd300, 2, 1, 1, 0, 0, 500000, &Led, &Block) == STATUS_DEVICE_CONFIGURATION_ERROR);
    HOST_CHECK(Describe(3, 0xd300, 1, 0, 0, 0, 0, 500000, &Led, &Block) == STATUS_DEVICE_CONFIGURATION_ERROR);
    HOST_CHECK(Describe(3, 0xd300, 1, 4, 0, 0, 0, 500000, &Led, &Block) == STATUS_DEVICE_CONFIGURATION_ERROR);
    HOST_CHECK(Describe(3, 0xd300, 4, 1, 2, 3, 1, 500000, &Led, &Block) == STATUS_DEVICE_CONFIGURATION_ERROR);
    HOST_CHECK(Describe(16, 0xd300, 2, 1, 2, 0, 0, 500000, &Led, &Block) == STATUS_DEVICE_CONFIGURATION_ERROR);
    HOST_CHECK(Describe(3, 0xd310, 2, 1, 2, 0, 0, 500000, &Led, &Block) == STATUS_DEVICE_CONFIGURATION_ERROR);
}

static VOID Reset(VOID)
{
    memset(Chip, 0, sizeof(Chip));
    Chip[0x04] = 0x18;
    Chip[0x05] = 3;
    /* The firmware left it on */
    Chip[0x46] = 0x80;
    Chip[0x4C] = 4;
    FailWrite = NO_FAILURE;
    DeadBus = NoFlash = FALSE;
    ShortWhenLit = 0;
    Lost = Available = Sent = 0;
    FlashInitialize(&State);
    State.Led.Channels = 3;
    State.Led.TopCode = 49;
    State.Led.Block.Write = (PVOID)1;
    HOST_CHECK(FlashPowerUp(&State) == STATUS_SUCCESS);
    HOST_CHECK(!Lit());
    HOST_CHECK(Chip[0xEA] == 49 && Chip[0xEC] == 0 && Chip[0x76] == 7);
}

static NTSTATUS Lamp(PVOID File, ULONG Code, PVOID Buffer, ULONG Input, ULONG Output, PULONG_PTR Information)
{
    ULONG_PTR Ignored;

    return FlashLampControl(&State, File, Code, Buffer, Input, Output, Information ? Information : &Ignored);
}

static NTSTATUS Emit(PVOID File, BOOLEAN On)
{
    return Lamp(File, IOCTL_LAMP_SET_EMITTING_LIGHT, &On, sizeof(On), 0, NULL);
}

static NTSTATUS Intensity(PVOID File, UCHAR Percent)
{
    return Lamp(File, IOCTL_LAMP_SET_INTENSITY_WHITE, &Percent, sizeof(Percent), 0, NULL);
}

static ULONG Emitting(PVOID File)
{
    ULONG Value = 0xCCCCCCCC;
    ULONG_PTR Information;

    HOST_CHECK(Lamp(File, IOCTL_LAMP_GET_EMITTING_LIGHT, &Value, 0, sizeof(Value), &Information) == STATUS_SUCCESS);
    HOST_CHECK(Information == sizeof(ULONG));
    return Value;
}

static VOID TestLamp(VOID)
{
    PVOID A = (PVOID)1, B = (PVOID)2;
    UCHAR Bytes[4];
    ULONG_PTR Information;
    LAMP_MODE Mode;

    Reset();
    HOST_CHECK(FlashOpenLamp(&State, A) == STATUS_SUCCESS);
    HOST_CHECK(FlashOpenLamp(&State, B) == STATUS_ACCESS_DENIED);
    HOST_CHECK(Emit(B, TRUE) == STATUS_ACCESS_DENIED && !Lit());

    memset(Bytes, 0xCC, sizeof(Bytes));
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_CAPABILITIES_WHITE, Bytes, 0, 1, &Information) == STATUS_SUCCESS);
    HOST_CHECK(Bytes[0] == TRUE && Bytes[1] == 0xCC && Information == 1);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_CAPABILITIES_COLOR, Bytes, 0, 2, &Information) == STATUS_SUCCESS);
    HOST_CHECK(Bytes[0] == FALSE && Bytes[1] == FALSE && Information == 2);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_CAPABILITIES_COLOR, Bytes, 0, 1, &Information) == STATUS_BUFFER_TOO_SMALL && !Information);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_CAPABILITIES_WHITE, NULL, 0, 0, NULL) == STATUS_BUFFER_TOO_SMALL);

    Mode = LAMP_MODE_COLOR;
    HOST_CHECK(Lamp(A, IOCTL_LAMP_SET_MODE, &Mode, sizeof(Mode), 0, NULL) == STATUS_NOT_SUPPORTED);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_MODE, &Mode, 0, sizeof(Mode), &Information) == STATUS_SUCCESS);
    HOST_CHECK(Mode == LAMP_MODE_WHITE && Information == 4);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_SET_MODE, &Mode, sizeof(Mode), 0, NULL) == STATUS_SUCCESS);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_SET_MODE, &Mode, 1, 0, NULL) == STATUS_BUFFER_TOO_SMALL);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_INTENSITY_COLOR, Bytes, 0, 3, NULL) == STATUS_NOT_SUPPORTED);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_SET_INTENSITY_COLOR, Bytes, 3, 0, NULL) == STATUS_NOT_SUPPORTED);
    HOST_CHECK(Lamp(A, CTL_CODE(IOCTL_LAMP_BASE, 10, METHOD_BUFFERED, FILE_ANY_ACCESS), Bytes, 4, 4, NULL) == STATUS_INVALID_DEVICE_REQUEST);
    HOST_CHECK(Lamp(A, IOCTL_QCOM_FLASH_SET_TORCH, Bytes, 4, 4, NULL) == STATUS_INVALID_DEVICE_REQUEST);

    /* Intensity alone lights nothing */
    HOST_CHECK(Intensity(A, 100) == STATUS_SUCCESS && !Lit() && !Emitting(A));
    HOST_CHECK(Emit(A, TRUE) == STATUS_SUCCESS && Lit() && Chip[0x43] == 49 && Chip[0x44] == 49);
    HOST_CHECK(Emitting(A) == 1);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_EMITTING_LIGHT, Bytes, 0, 1, &Information) == STATUS_SUCCESS && Bytes[0] == TRUE && Information == 1);
    HOST_CHECK(Intensity(A, 50) == STATUS_SUCCESS && Lit() && Chip[0x43] == 24);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_INTENSITY_WHITE, Bytes, 0, 1, &Information) == STATUS_SUCCESS && Bytes[0] == 50 && Information == 1);
    HOST_CHECK(Intensity(A, 101) == STATUS_INVALID_PARAMETER && Lit() && State.Percent == 50);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_SET_INTENSITY_WHITE, NULL, 0, 0, NULL) == STATUS_BUFFER_TOO_SMALL);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_SET_EMITTING_LIGHT, NULL, 0, 0, NULL) == STATUS_BUFFER_TOO_SMALL && Lit());
    HOST_CHECK(Intensity(A, 0) == STATUS_SUCCESS && !Lit() && Emitting(A) == 1);
    HOST_CHECK(Intensity(A, 1) == STATUS_SUCCESS && Lit() && Chip[0x43] == 0);
    HOST_CHECK(Emit(A, FALSE) == STATUS_SUCCESS && !Lit() && !Emitting(A));

    /* The light goes out with its program, and the next one starts afresh */
    HOST_CHECK(Emit(A, TRUE) == STATUS_SUCCESS && Lit());
    FlashCloseLamp(&State, B);
    HOST_CHECK(Lit());
    FlashCloseLamp(&State, A);
    HOST_CHECK(!Lit());
    HOST_CHECK(FlashOpenLamp(&State, B) == STATUS_SUCCESS && !Emitting(B) && State.Percent == QCOM_FLASH_DEFAULT_PERCENT);

    HOST_CHECK(Emit(B, TRUE) == STATUS_SUCCESS && Lit());
    FlashPowerDown(&State);
    HOST_CHECK(!Lit() && FlashPowerUp(&State) == STATUS_SUCCESS && !Lit() && !Emitting(B));
    HOST_CHECK(!Lost && !Available);
}

static VOID TestFaults(VOID)
{
    PVOID A = (PVOID)1;
    ULONG Index, Failures = 0;

    Reset();
    HOST_CHECK(FlashOpenLamp(&State, A) == STATUS_SUCCESS);
    ShortWhenLit = 0x04;
    HOST_CHECK(Emit(A, TRUE) == STATUS_DEVICE_HARDWARE_ERROR && !Lit() && !Emitting(A));
    /* The third channel has nothing to do with this LED */
    ShortWhenLit = 0x10;
    HOST_CHECK(Emit(A, TRUE) == STATUS_SUCCESS && Lit());
    HOST_CHECK(Emit(A, FALSE) == STATUS_SUCCESS);
    ShortWhenLit = 0;

    /* One failed write anywhere leaves no light behind */
    for (Index = 0; Index < 32; ++Index)
    {
        Writes = 0;
        FailWrite = Index;
        if (NT_SUCCESS(Emit(A, TRUE)))
            break;
        ++Failures;
        HOST_CHECK(!Lit() && !Emitting(A));
    }
    HOST_CHECK(Failures == 11);
    FailWrite = NO_FAILURE;
    HOST_CHECK(Lit());

    /* Darkness that failed is tried again */
    DeadBus = TRUE;
    HOST_CHECK(Emit(A, FALSE) == STATUS_IO_TIMEOUT && Lit() && Emitting(A) == 1);
    FlashCloseLamp(&State, A);
    HOST_CHECK(Lit());
    DeadBus = FALSE;
    FlashPowerDown(&State);
    HOST_CHECK(!Lit());

    Chip[0x05] = 4;
    Chip[0xEA] = 0;
    HOST_CHECK(FlashPowerUp(&State) == STATUS_SUCCESS && Chip[0xEC] == 49 && Chip[0xEA] == 0);
    Chip[0x05] = 7;
    HOST_CHECK(FlashPowerUp(&State) == STATUS_NOT_SUPPORTED);
    Chip[0x04] = 0x17;
    HOST_CHECK(FlashPowerUp(&State) == STATUS_NOT_SUPPORTED);
}

static NTSTATUS Torch(PKSFILTER Filter, BOOLEAN Set, CAM_TORCH_DATA *Data, ULONG Length, PULONG_PTR Information)
{
    PIRP Irp = HostAllocateIrp(2);
    KSPROPERTY Request = { 0 };
    const KSPROPERTY_ITEM *Item = CamRearControls.PropertySets[0].PropertyItem;
    NTSTATUS Status;

    HOST_CHECK(Item->PropertyId == KSPROPERTY_CAMERACONTROL_EXTENDED_TORCHMODE && Item->MinData == 0);
    IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength = Length;
    Asked = Filter;
    Status = (Set ? Item->SetPropertyHandler : Item->GetPropertyHandler)(Irp, &Request, Length ? Data : NULL);
    if (Information)
        *Information = Irp->IoStatus.Information;
    free(Irp);
    return Status;
}

static NTSTATUS SetTorch(PKSFILTER Filter, ULONGLONG Flags, ULONGLONG Power)
{
    CAM_TORCH_DATA Data;

    memset(&Data, 0, sizeof(Data));
    Data.Header.Version = 1;
    Data.Header.PinId = KSCAMERA_EXTENDEDPROP_FILTERSCOPE;
    Data.Header.Size = sizeof(Data);
    Data.Header.Flags = Flags;
    Data.Power.Value.ull = Power;
    return Torch(Filter, TRUE, &Data, sizeof(Data), NULL);
}

static VOID TestTorch(VOID)
{
    PVOID A = (PVOID)1, B = (PVOID)2;
    CAM_TORCH_DATA Data;
    ULONG_PTR Information;
    UCHAR Byte;
    LAMP_MODE Mode = LAMP_MODE_WHITE;

    C_ASSERT(sizeof(CAM_TORCH_DATA) == 40);
    Reset();
    Units[0].Index = CAM_REAR;
    Units[1].Index = CAM_FRONT;
    Rear.Unit = &Units[0];
    Front.Unit = &Units[1];
    RearFactory.Context = &Rear;
    FrontFactory.Context = &Front;
    KeInitializeMutex(&Rear.TorchLock, 0);
    KeInitializeMutex(&Front.TorchLock, 0);
    /* The streaming library starts every filter with the context of its factory */
    First.Context = Second.Context = &Rear;
    FrontFilter.Context = &Front;
    HOST_CHECK(CamTorchDispatch.Create(&First, NULL) == STATUS_SUCCESS);
    HOST_CHECK(CamTorchDispatch.Create(&Second, NULL) == STATUS_SUCCESS);

    HOST_CHECK(Torch(&First, FALSE, NULL, 0, &Information) == STATUS_BUFFER_OVERFLOW && Information == 40);
    HOST_CHECK(Torch(&First, FALSE, &Data, 39, &Information) == STATUS_BUFFER_TOO_SMALL && !Information);
    HOST_CHECK(Torch(&First, TRUE, &Data, 39, NULL) == STATUS_BUFFER_TOO_SMALL);
    HOST_CHECK(Torch(&First, FALSE, &Data, 48, &Information) == STATUS_SUCCESS && Information == 40);
    HOST_CHECK(Data.Header.Version == 1 && Data.Header.PinId == 0xFFFFFFFF && Data.Header.Size == 40 && Data.Header.Result == 0);
    HOST_CHECK(Data.Header.Flags == 0 && Data.Header.Capability == 3 && Data.Power.Value.ull <= 100);
    HOST_CHECK(SetTorch(&First, 3, 0) == STATUS_INVALID_PARAMETER);
    HOST_CHECK(SetTorch(&First, 4, 0) == STATUS_INVALID_PARAMETER);
    HOST_CHECK(SetTorch(&First, 2, 101) == STATUS_INVALID_PARAMETER);
    HOST_CHECK(SetTorch(&First, 2, 0x100000001ULL) == STATUS_INVALID_PARAMETER);

    /* A flashlight program loses the LED to the camera without being asked */
    HOST_CHECK(FlashOpenLamp(&State, A) == STATUS_SUCCESS && Emit(A, TRUE) == STATUS_SUCCESS && Lit());
    HOST_CHECK(SetTorch(&First, 2, 100) == STATUS_SUCCESS && !Sent && Chip[0x43] == 24);
    CamOpenFlash(&Rear, &First);
    HOST_CHECK(References == 1 && Lost == 1 && !Available && Lit() && Chip[0x43] == 49);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_CAPABILITIES_WHITE, &Byte, 0, 1, NULL) == STATUS_SUCCESS);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_CAPABILITIES_COLOR, &Data, 0, 2, NULL) == STATUS_SUCCESS);
    HOST_CHECK(Emit(A, FALSE) == STATUS_RESOURCE_IN_USE && Intensity(A, 1) == STATUS_RESOURCE_IN_USE);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_MODE, &Mode, 0, 4, NULL) == STATUS_RESOURCE_IN_USE);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_SET_MODE, &Mode, 4, 0, NULL) == STATUS_RESOURCE_IN_USE);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_INTENSITY_WHITE, &Byte, 0, 1, NULL) == STATUS_RESOURCE_IN_USE);
    HOST_CHECK(Lamp(A, IOCTL_LAMP_GET_EMITTING_LIGHT, &Byte, 0, 1, NULL) == STATUS_RESOURCE_IN_USE);
    HOST_CHECK(Lit());

    /* It may come and go meanwhile, without an effect on the torch */
    FlashCloseLamp(&State, A);
    HOST_CHECK(Lit() && FlashOpenLamp(&State, B) == STATUS_SUCCESS && Emit(B, TRUE) == STATUS_RESOURCE_IN_USE);

    /* Another client of the camera only changes its own setting */
    HOST_CHECK(Torch(&Second, FALSE, &Data, 40, NULL) == STATUS_SUCCESS && Data.Header.Flags == 0);
    HOST_CHECK(SetTorch(&Second, 0, 0) == STATUS_SUCCESS && Lit());
    HOST_CHECK(SetTorch(&First, 2, 0) == STATUS_SUCCESS && Lit() && Chip[0x43] == 0);
    HOST_CHECK(SetTorch(&First, 1, 77) == STATUS_SUCCESS && Lit() && Chip[0x43] == 24);
    HOST_CHECK(Torch(&First, FALSE, &Data, 40, NULL) == STATUS_SUCCESS && Data.Header.Flags == 1);
    ShortWhenLit = 1;
    HOST_CHECK(SetTorch(&First, 2, 60) == STATUS_DEVICE_HARDWARE_ERROR && !Lit());
    ShortWhenLit = 0;
    Chip[0x08] = 0;
    HOST_CHECK(Torch(&First, FALSE, &Data, 40, NULL) == STATUS_SUCCESS && Data.Header.Flags == 1);
    HOST_CHECK(SetTorch(&First, 0, 0) == STATUS_SUCCESS && !Lit());
    HOST_CHECK(SetTorch(&First, 1, 0) == STATUS_SUCCESS && Lit());
    CamCloseFlash(&Rear);
    HOST_CHECK(!Lit() && !References && Lost == 1 && Available == 1);
    CamCloseFlash(&Rear);
    HOST_CHECK(Available == 1);

    /* The flashlight has to be switched on again by its program */
    HOST_CHECK(!Emitting(B) && Emit(B, TRUE) == STATUS_SUCCESS && Lit());
    CamOpenFlash(&Rear, &Second);
    HOST_CHECK(!Lit() && Lost == 2);
    CamCloseFlash(&Rear);

    /* The front camera leaves the flashlight alone */
    HOST_CHECK(Emit(B, TRUE) == STATUS_SUCCESS && Lit());
    CamOpenFlash(&Front, &FrontFilter);
    HOST_CHECK(Lit() && Lost == 2 && !References);
    CamCloseFlash(&Front);
    HOST_CHECK(Lit());

    NoFlash = TRUE;
    HOST_CHECK(Torch(&First, FALSE, &Data, 40, NULL) == STATUS_NOT_FOUND);
    HOST_CHECK(SetTorch(&First, 1, 0) == STATUS_NOT_FOUND);
    CamOpenFlash(&Rear, &First);
    HOST_CHECK(!References && Lit());
    CamCloseFlash(&Rear);
    free(First.Context);
    free(Second.Context);
    HOST_CHECK(HostPoolAllocations == HostPoolFrees);
}

int main(void)
{
    TestDescribe();
    TestLamp();
    TestFaults();
    TestTorch();
    return HOST_CHECK_DONE();
}
