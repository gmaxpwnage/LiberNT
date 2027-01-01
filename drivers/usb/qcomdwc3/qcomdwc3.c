/*
 * PROJECT:     LiberNT Qualcomm USB Glue Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Powers the Qualcomm SDM670 USB controller as a host and enumerates its xHCI core
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <initguid.h>
#include "qcomdwc3.h"

#define NDEBUG
#include <debug.h>

DRIVER_INITIALIZE DriverEntry;

NTSYSAPI
BOOLEAN
NTAPI
HalArm64TranslateDeviceTreeInterrupt(
    _In_reads_bytes_(CompatibleLength) const CHAR *Compatible,
    _In_ ULONG CompatibleLength,
    _In_reads_(CellCount) const ULONG *Cells,
    _In_ ULONG CellCount,
    _Out_ PULONG Gsi,
    _Out_ PBOOLEAN EdgeTriggered);

static ULONG
QcomDwc3Read(_In_ PUCHAR Base, _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Base + Offset));
}

static VOID
QcomDwc3Write(_In_ PUCHAR Base, _In_ ULONG Offset, _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Base + Offset), Value);
}

static VOID
QcomDwc3Update(_In_ PUCHAR Base, _In_ ULONG Offset, _In_ ULONG Clear, _In_ ULONG Set)
{
    QcomDwc3Write(Base, Offset, (QcomDwc3Read(Base, Offset) & ~Clear) | Set);
    (VOID)QcomDwc3Read(Base, Offset);
}

static BOOLEAN
QcomDwc3Poll(_In_ PUCHAR Base, _In_ ULONG Offset, _In_ ULONG Mask, _In_ ULONG Wanted)
{
    ULONG Retry;

    for (Retry = 0; Retry < 2000; ++Retry)
    {
        if ((QcomDwc3Read(Base, Offset) & Mask) == Wanted)
            return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

static PUCHAR
QcomDwc3MapPhandle(_In_ PFDT_DRIVER_TREE Tree, _In_ ULONG Node, _In_z_ PCSTR Name, _In_ ULONG Needed,
                   _Out_ PULONG Size)
{
    const UCHAR *Property;
    ULONG Length, Target;
    PUCHAR Base;

    *Size = 0;
    Property = FdtGetProperty(&Tree->Fdt, Node, Name, &Length);
    if (!Property || Length < sizeof(ULONG))
        return NULL;
    Target = FdtDriverFindPhandle(Tree, FdtReadBigEndian32(Property));
    if (Target == FDT_NO_NODE)
        return NULL;
    Base = FdtDriverMapReg(Tree, Target, 0, NULL, Size);
    if (Base && *Size < Needed)
    {
        MmUnmapIoSpace(Base, *Size);
        Base = NULL;
    }
    return Base;
}

static NTSTATUS
QcomDwc3FindCore(_Inout_ PQCOM_DWC3_EXTENSION Extension, _In_ PFDT_DRIVER_TREE Tree, _Out_ PULONG Core)
{
    ULONG Node, Up, Controller, Phandle, Length, CompatibleLength, CellCount, Index, Cells[4];
    const UCHAR *Interrupts;
    const CHAR *Compatible;
    ULONG64 Size;

    *Core = FdtDriverFindChild(Tree, Tree->Node, "snps,dwc3");
    if (*Core == FDT_NO_NODE || !FdtDriverReadReg(Tree, *Core, 0, &Extension->CoreBase, &Size) ||
        Size < DWC3_REGISTER_SPAN || Size > MAXULONG)
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    Extension->CoreSize = (ULONG)Size;

    for (Node = *Core; !FdtReadU32(&Tree->Fdt, Node, "interrupt-parent", &Phandle); Node = Up)
    {
        Up = Node == FdtRootNode(&Tree->Fdt) ? FDT_NO_NODE : FdtDriverFindParentNode(Tree, Node);
        if (Up == FDT_NO_NODE)
            return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    Controller = FdtDriverFindPhandle(Tree, Phandle);
    if (Controller == FDT_NO_NODE)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Compatible = FdtGetProperty(&Tree->Fdt, Controller, "compatible", &CompatibleLength);
    Interrupts = FdtGetProperty(&Tree->Fdt, *Core, "interrupts", &Length);
    if (!Compatible || !Interrupts || !FdtReadU32(&Tree->Fdt, Controller, "#interrupt-cells", &CellCount) ||
        !CellCount || CellCount > RTL_NUMBER_OF(Cells) || Length < CellCount * sizeof(ULONG))
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    for (Index = 0; Index < CellCount; ++Index)
        Cells[Index] = FdtReadBigEndian32(Interrupts + Index * sizeof(ULONG));
    if (!HalArm64TranslateDeviceTreeInterrupt(Compatible, CompatibleLength, Cells, CellCount,
                                              &Extension->CoreInterrupt, &Extension->CoreInterruptEdge))
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    return STATUS_SUCCESS;
}

static BOOLEAN
QcomDwc3SetClockSource(_In_ PUCHAR Gcc, _In_ ULONG Source, _In_ ULONG Config)
{
    QcomDwc3Write(Gcc, Source + GCC_SOURCE_M, 0);
    QcomDwc3Write(Gcc, Source + GCC_SOURCE_N, 0);
    QcomDwc3Write(Gcc, Source + GCC_SOURCE_D, 0);
    QcomDwc3Update(Gcc, Source + GCC_SOURCE_CONFIG, GCC_SOURCE_CONFIG_MASK, Config);
    QcomDwc3Update(Gcc, Source + GCC_SOURCE_COMMAND, 0, GCC_SOURCE_COMMAND_UPDATE);
    return QcomDwc3Poll(Gcc, Source + GCC_SOURCE_COMMAND, GCC_SOURCE_COMMAND_UPDATE, 0);
}

static BOOLEAN
QcomDwc3EnableClock(_In_ PUCHAR Gcc, _In_ ULONG Clock)
{
    ULONG Retry, State;

    QcomDwc3Update(Gcc, Clock, 0, GCC_CLOCK_ENABLE);
    for (Retry = 0; Retry < 200; ++Retry)
    {
        State = QcomDwc3Read(Gcc, Clock) & GCC_CLOCK_STATE_MASK;
        if (State == GCC_CLOCK_STATE_ON || State == GCC_CLOCK_STATE_NOC_ON)
            return TRUE;
        KeStallExecutionProcessor(1);
    }
    DPRINT1("qcomdwc3: clock %lx is stuck off: %lx\n", Clock, QcomDwc3Read(Gcc, Clock));
    return FALSE;
}

static VOID
QcomDwc3PulseReset(_In_ PUCHAR Gcc, _In_ ULONG Reset)
{
    QcomDwc3Update(Gcc, Reset, 0, GCC_RESET_ASSERT);
    KeStallExecutionProcessor(500);
    QcomDwc3Update(Gcc, Reset, GCC_RESET_ASSERT, 0);
    KeStallExecutionProcessor(500);
}

static NTSTATUS
QcomDwc3StartClocks(_In_ PUCHAR Gcc)
{
    static const ULONG Clocks[] =
    {
        GCC_USB_PHY_CFG_AHB2PHY, GCC_CFG_NOC_USB3_PRIM_AXI, GCC_USB30_PRIM_MASTER,
        GCC_AGGRE_USB3_PRIM_AXI, GCC_USB30_PRIM_SLEEP, GCC_USB30_PRIM_MOCK_UTMI
    };
    ULONG Index;

    QcomDwc3Update(Gcc, GCC_USB30_PRIM_POWER, GCC_POWER_COLLAPSE, 0);
    if (!QcomDwc3Poll(Gcc, GCC_USB30_PRIM_POWER + GCC_POWER_STATUS, GCC_POWER_STATUS_UP, GCC_POWER_STATUS_UP))
    {
        DPRINT1("qcomdwc3: controller power did not come up\n");
        return STATUS_IO_TIMEOUT;
    }
    if (!QcomDwc3SetClockSource(Gcc, GCC_USB30_PRIM_MASTER_SOURCE, GCC_SOURCE_GPLL0 | GCC_SOURCE_DIVIDE_BY_4_5) ||
        !QcomDwc3SetClockSource(Gcc, GCC_USB30_PRIM_UTMI_SOURCE, GCC_SOURCE_CXO | GCC_SOURCE_DIVIDE_BY_1))
    {
        DPRINT1("qcomdwc3: clock source did not switch\n");
        return STATUS_IO_TIMEOUT;
    }
    for (Index = 0; Index < RTL_NUMBER_OF(Clocks); ++Index)
    {
        if (!QcomDwc3EnableClock(Gcc, Clocks[Index]))
            return STATUS_IO_TIMEOUT;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
QcomDwc3StartPhy(_In_ PUCHAR Phy)
{
    static const struct
    {
        ULONG Offset;
        ULONG Value;
    } Settings[] =
    {
        { QUSB2_PLL_ANALOG_CONTROLS_TWO, 0x03 },
        { QUSB2_PLL_CLOCK_INVERTERS, 0x7C },
        { QUSB2_PLL_CMODE, 0x80 },
        { QUSB2_PLL_LOCK_DELAY, 0x0A },
        { QUSB2_PLL_DIGITAL_TIMERS_TWO, 0x19 },
        { QUSB2_PLL_BIAS_CONTROL_1, 0x40 },
        { QUSB2_PLL_BIAS_CONTROL_2, 0x20 },
        { QUSB2_PWR_CTRL2, 0x21 },
        { QUSB2_IMP_CTRL1, 0x00 },
        { QUSB2_IMP_CTRL2, 0x58 },
        { QUSB2_PORT_TUNE1, 0x30 },
        { QUSB2_PORT_TUNE2, 0x29 },
        { QUSB2_PORT_TUNE3, 0xCA },
        { QUSB2_PORT_TUNE4, 0x04 },
        { QUSB2_PORT_TUNE5, 0x03 },
        { QUSB2_CHG_CTRL2, 0x00 },
    };
    ULONG Index;

    QcomDwc3Update(Phy, QUSB2_PWR_CTRL1, 0,
                   QUSB2_PWR_CTRL1_VREF_TRIM | QUSB2_PWR_CTRL1_CLAMP_N_EN | QUSB2_PWR_CTRL1_POWER_DOWN);
    for (Index = 0; Index < RTL_NUMBER_OF(Settings); ++Index)
        QcomDwc3Write(Phy, Settings[Index].Offset, Settings[Index].Value);
    QcomDwc3Update(Phy, QUSB2_PWR_CTRL1, QUSB2_PWR_CTRL1_POWER_DOWN, 0);
    KeStallExecutionProcessor(250);
    if (!QcomDwc3Poll(Phy, QUSB2_PLL_COMMON_STATUS_ONE, QUSB2_PLL_CORE_READY, QUSB2_PLL_CORE_READY))
    {
        DPRINT1("qcomdwc3: USB2 PHY PLL did not lock: %lx\n", QcomDwc3Read(Phy, QUSB2_PLL_COMMON_STATUS_ONE));
        return STATUS_IO_TIMEOUT;
    }
    return STATUS_SUCCESS;
}

static VOID
QcomDwc3StartWrapper(_In_ PUCHAR Wrapper, _In_ BOOLEAN UtmiPipeClock)
{
    if (UtmiPipeClock)
    {
        /* No SuperSpeed PHY is wired up, so the core has to run its PIPE side from the UTMI clock */
        QcomDwc3Update(Wrapper, QSCRATCH_GENERAL_CFG, 0, QSCRATCH_PIPE_UTMI_CLK_DIS);
        KeStallExecutionProcessor(100);
        QcomDwc3Update(Wrapper, QSCRATCH_GENERAL_CFG, 0, QSCRATCH_PIPE_UTMI_CLK_SEL | QSCRATCH_PIPE3_PHYSTATUS_SW);
        KeStallExecutionProcessor(100);
        QcomDwc3Update(Wrapper, QSCRATCH_GENERAL_CFG, QSCRATCH_PIPE_UTMI_CLK_DIS, 0);
    }

    /* The firmware forces these on for device mode */
    QcomDwc3Update(Wrapper, QSCRATCH_SS_PHY_CTRL, QSCRATCH_LANE0_PWR_PRESENT, 0);
    QcomDwc3Update(Wrapper, QSCRATCH_HS_PHY_CTRL, QSCRATCH_UTMI_OTG_VBUS_VALID | QSCRATCH_SW_SESSVLD_SEL, 0);
}

static NTSTATUS
QcomDwc3StartCore(_In_ PUCHAR Core)
{
    ULONG Identifier = QcomDwc3Read(Core, DWC3_GSNPSID);

    if ((Identifier & 0xFFFF0000UL) != 0x55330000UL && (Identifier & 0xFFFF0000UL) != 0x33310000UL)
    {
        DPRINT1("qcomdwc3: unexpected core identifier %lx\n", Identifier);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    /* Host mode regardless of dr_mode: there is no USB device mode support to hand the port to */
    QcomDwc3Update(Core, DWC3_GCTL, DWC3_GCTL_PRTCAP_MASK, DWC3_GCTL_PRTCAP_HOST);
    QcomDwc3Update(Core, DWC3_GUSB2PHYCFG, DWC3_GUSB2PHYCFG_SUSPHY | DWC3_GUSB2PHYCFG_ENBLSLPM, 0);
    QcomDwc3Update(Core, DWC3_GUSB3PIPECTL, DWC3_GUSB3PIPECTL_SUSPHY, 0);
    DPRINT1("qcomdwc3: core %lx is ready as host\n", Identifier);
    return STATUS_SUCCESS;
}

static NTSTATUS
QcomDwc3PowerUp(_Inout_ PQCOM_DWC3_EXTENSION Extension)
{
    ULONG CoreNode, GccSize = 0, PhySize = 0, WrapperSize = 0, Length;
    PUCHAR Gcc = NULL, Phy = NULL, Wrapper = NULL, Core = NULL;
    PHYSICAL_ADDRESS CoreAddress;
    BOOLEAN UtmiPipeClock;
    FDT_DRIVER_TREE Tree;
    NTSTATUS Status;

    Status = FdtDriverOpen(Extension->PhysicalDevice, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = QcomDwc3FindCore(Extension, &Tree, &CoreNode);
    if (!NT_SUCCESS(Status))
        goto Done;
    UtmiPipeClock = FdtGetProperty(&Tree.Fdt, Tree.Node, "qcom,select-utmi-as-pipe-clk", &Length) != NULL;

    CoreAddress.QuadPart = (LONGLONG)Extension->CoreBase;
    Gcc = QcomDwc3MapPhandle(&Tree, Tree.Node, "resets", GCC_REGISTER_SPAN, &GccSize);
    Phy = QcomDwc3MapPhandle(&Tree, CoreNode, "phys", QUSB2_REGISTER_SPAN, &PhySize);
    Wrapper = FdtDriverMapReg(&Tree, Tree.Node, 0, NULL, &WrapperSize);
    Core = MmMapIoSpace(CoreAddress, DWC3_REGISTER_SPAN, MmNonCached);
    if (!Gcc || !Phy || !Wrapper || WrapperSize < QSCRATCH_REGISTER_SPAN || !Core)
    {
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        goto Done;
    }

    Status = QcomDwc3StartClocks(Gcc);
    if (!NT_SUCCESS(Status))
        goto Done;
    QcomDwc3PulseReset(Gcc, GCC_USB30_PRIM_RESET);
    QcomDwc3PulseReset(Gcc, GCC_QUSB2PHY_PRIM_RESET);
    Status = QcomDwc3StartPhy(Phy);
    if (!NT_SUCCESS(Status))
        goto Done;
    QcomDwc3StartWrapper(Wrapper, UtmiPipeClock);
    Status = QcomDwc3StartCore(Core);

Done:
    if (Core)
        MmUnmapIoSpace(Core, DWC3_REGISTER_SPAN);
    if (Wrapper)
        MmUnmapIoSpace(Wrapper, WrapperSize);
    if (Phy)
        MmUnmapIoSpace(Phy, PhySize);
    if (Gcc)
        MmUnmapIoSpace(Gcc, GccSize);
    FdtDriverClose(&Tree);
    return Status;
}

static NTSTATUS
QcomDwc3QueryBusInterface(_In_ PQCOM_DWC3_EXTENSION Extension)
{
    PDEVICE_OBJECT Top = IoGetAttachedDeviceReference(Extension->LowerDevice);
    IO_STATUS_BLOCK IoStatus;
    PIO_STACK_LOCATION Stack;
    KEVENT Event;
    NTSTATUS Status;
    PIRP Irp;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_PNP, Top, NULL, 0, NULL, &Event, &IoStatus);
    if (!Irp)
    {
        ObDereferenceObject(Top);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    Stack->Parameters.QueryInterface.InterfaceType = &GUID_BUS_INTERFACE_STANDARD;
    Stack->Parameters.QueryInterface.Size = sizeof(BUS_INTERFACE_STANDARD);
    Stack->Parameters.QueryInterface.Version = 1;
    Stack->Parameters.QueryInterface.Interface = (PINTERFACE)&Extension->BusInterface;
    Stack->Parameters.QueryInterface.InterfaceSpecificData = NULL;
    Status = IoCallDriver(Top, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    ObDereferenceObject(Top);
    Extension->BusInterfaceValid = NT_SUCCESS(Status);
    return Status;
}

static NTSTATUS
QcomDwc3CreateChild(_In_ PQCOM_DWC3_EXTENSION Extension)
{
    PQCOM_DWC3_EXTENSION ChildExtension;
    PDEVICE_OBJECT Child;
    NTSTATUS Status;

    if (Extension->Child)
        return STATUS_SUCCESS;
    Status = IoCreateDevice(Extension->Self->DriverObject, sizeof(QCOM_DWC3_EXTENSION), NULL,
                            FILE_DEVICE_CONTROLLER, FILE_AUTOGENERATED_DEVICE_NAME, FALSE, &Child);
    if (!NT_SUCCESS(Status))
        return Status;
    ChildExtension = Child->DeviceExtension;
    RtlZeroMemory(ChildExtension, sizeof(*ChildExtension));
    ChildExtension->Type = QCOM_DWC3_PDO;
    ChildExtension->Self = Child;
    ChildExtension->Parent = Extension;
    ChildExtension->CoreBase = Extension->CoreBase;
    ChildExtension->CoreSize = Extension->CoreSize;
    ChildExtension->CoreInterrupt = Extension->CoreInterrupt;
    ChildExtension->CoreInterruptEdge = Extension->CoreInterruptEdge;
    Child->Flags &= ~DO_DEVICE_INITIALIZING;
    Extension->Child = Child;
    Extension->ChildReported = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS
QcomDwc3CopyString(_In_reads_bytes_(Size) const WCHAR *Source, _In_ SIZE_T Size, _Out_ PULONG_PTR Information)
{
    PWCHAR Copy = ExAllocatePoolWithTag(PagedPool, Size, QCOM_DWC3_TAG);

    if (!Copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Copy, Source, Size);
    *Information = (ULONG_PTR)Copy;
    return STATUS_SUCCESS;
}

static NTSTATUS
QcomDwc3ChildResources(_In_ PQCOM_DWC3_EXTENSION Extension, _Out_ PULONG_PTR Information)
{
    SIZE_T Size = FIELD_OFFSET(CM_RESOURCE_LIST, List[0].PartialResourceList.PartialDescriptors[2]);
    PCM_RESOURCE_LIST List = ExAllocatePoolWithTag(PagedPool, Size, QCOM_DWC3_TAG);
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Resource;

    if (!List)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(List, Size);
    List->Count = 1;
    List->List[0].InterfaceType = Internal;
    List->List[0].PartialResourceList.Version = 1;
    List->List[0].PartialResourceList.Revision = 1;
    List->List[0].PartialResourceList.Count = 2;
    Resource = &List->List[0].PartialResourceList.PartialDescriptors[0];
    Resource->Type = CmResourceTypeMemory;
    Resource->ShareDisposition = CmResourceShareDeviceExclusive;
    Resource->Flags = CM_RESOURCE_MEMORY_READ_WRITE;
    Resource->u.Memory.Start.QuadPart = (LONGLONG)Extension->CoreBase;
    Resource->u.Memory.Length = Extension->CoreSize;
    Resource++;
    Resource->Type = CmResourceTypeInterrupt;
    Resource->ShareDisposition = CmResourceShareShared;
    Resource->Flags = Extension->CoreInterruptEdge ? CM_RESOURCE_INTERRUPT_LATCHED
                                                   : CM_RESOURCE_INTERRUPT_LEVEL_SENSITIVE;
    Resource->u.Interrupt.Level = Extension->CoreInterrupt;
    Resource->u.Interrupt.Vector = Extension->CoreInterrupt;
    Resource->u.Interrupt.Affinity = (KAFFINITY)-1;
    *Information = (ULONG_PTR)List;
    return STATUS_SUCCESS;
}

static NTSTATUS
QcomDwc3ChildRequirements(_In_ PQCOM_DWC3_EXTENSION Extension, _Out_ PULONG_PTR Information)
{
    SIZE_T Size = FIELD_OFFSET(IO_RESOURCE_REQUIREMENTS_LIST, List[0].Descriptors[2]);
    PIO_RESOURCE_REQUIREMENTS_LIST List = ExAllocatePoolWithTag(PagedPool, Size, QCOM_DWC3_TAG);
    PIO_RESOURCE_DESCRIPTOR Resource;

    if (!List)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(List, Size);
    List->ListSize = (ULONG)Size;
    List->InterfaceType = Internal;
    List->AlternativeLists = 1;
    List->List[0].Version = 1;
    List->List[0].Revision = 1;
    List->List[0].Count = 2;
    Resource = &List->List[0].Descriptors[0];
    Resource->Type = CmResourceTypeMemory;
    Resource->ShareDisposition = CmResourceShareDeviceExclusive;
    Resource->Flags = CM_RESOURCE_MEMORY_READ_WRITE;
    Resource->u.Memory.Length = Extension->CoreSize;
    Resource->u.Memory.Alignment = 1;
    Resource->u.Memory.MinimumAddress.QuadPart = (LONGLONG)Extension->CoreBase;
    Resource->u.Memory.MaximumAddress.QuadPart = (LONGLONG)(Extension->CoreBase + Extension->CoreSize - 1);
    Resource++;
    Resource->Type = CmResourceTypeInterrupt;
    Resource->ShareDisposition = CmResourceShareShared;
    Resource->Flags = Extension->CoreInterruptEdge ? CM_RESOURCE_INTERRUPT_LATCHED
                                                   : CM_RESOURCE_INTERRUPT_LEVEL_SENSITIVE;
    Resource->u.Interrupt.MinimumVector = Extension->CoreInterrupt;
    Resource->u.Interrupt.MaximumVector = Extension->CoreInterrupt;
    *Information = (ULONG_PTR)List;
    return STATUS_SUCCESS;
}

static NTSTATUS
QcomDwc3ChildPnp(_In_ PDEVICE_OBJECT DeviceObject, _Inout_ PIRP Irp)
{
    PQCOM_DWC3_EXTENSION Extension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = Irp->IoStatus.Status;

    switch (Stack->MinorFunction)
    {
        case IRP_MN_QUERY_ID:
            switch (Stack->Parameters.QueryId.IdType)
            {
                case BusQueryDeviceID:
                {
                    static const WCHAR Id[] = L"FDT\\snps_dwc3";
                    Status = QcomDwc3CopyString(Id, sizeof(Id), &Irp->IoStatus.Information);
                    break;
                }
                case BusQueryHardwareIDs:
                {
                    static const WCHAR Ids[] = L"FDT\\snps_dwc3\0";
                    Status = QcomDwc3CopyString(Ids, sizeof(Ids), &Irp->IoStatus.Information);
                    break;
                }
                case BusQueryInstanceID:
                {
                    static const WCHAR Id[] = L"0";
                    Status = QcomDwc3CopyString(Id, sizeof(Id), &Irp->IoStatus.Information);
                    break;
                }
                default:
                    break;
            }
            break;

        case IRP_MN_QUERY_DEVICE_TEXT:
            if (Stack->Parameters.QueryDeviceText.DeviceTextType == DeviceTextDescription)
            {
                static const WCHAR Text[] = L"Qualcomm USB xHCI controller";
                Status = QcomDwc3CopyString(Text, sizeof(Text), &Irp->IoStatus.Information);
            }
            break;

        case IRP_MN_QUERY_RESOURCES:
            Status = QcomDwc3ChildResources(Extension, &Irp->IoStatus.Information);
            break;

        case IRP_MN_QUERY_RESOURCE_REQUIREMENTS:
            Status = QcomDwc3ChildRequirements(Extension, &Irp->IoStatus.Information);
            break;

        case IRP_MN_QUERY_BUS_INFORMATION:
        {
            PPNP_BUS_INFORMATION Information = ExAllocatePoolWithTag(PagedPool, sizeof(*Information), QCOM_DWC3_TAG);

            if (!Information)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            Information->BusTypeGuid = GUID_BUS_TYPE_INTERNAL;
            Information->LegacyBusType = Internal;
            Information->BusNumber = 0;
            Irp->IoStatus.Information = (ULONG_PTR)Information;
            Status = STATUS_SUCCESS;
            break;
        }

        case IRP_MN_QUERY_CAPABILITIES:
        {
            PDEVICE_CAPABILITIES Capabilities = Stack->Parameters.DeviceCapabilities.Capabilities;

            if (!Capabilities || Capabilities->Version != 1 || Capabilities->Size < sizeof(*Capabilities))
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Capabilities->SilentInstall = TRUE;
            Capabilities->Removable = FALSE;
            Capabilities->SurpriseRemovalOK = FALSE;
            Status = STATUS_SUCCESS;
            break;
        }

        case IRP_MN_QUERY_INTERFACE:
            if (IsEqualGUID(Stack->Parameters.QueryInterface.InterfaceType, &GUID_BUS_INTERFACE_STANDARD) &&
                Extension->Parent && Extension->Parent->BusInterfaceValid &&
                Stack->Parameters.QueryInterface.Interface &&
                Stack->Parameters.QueryInterface.Size >= sizeof(BUS_INTERFACE_STANDARD))
            {
                PBUS_INTERFACE_STANDARD Interface = (PBUS_INTERFACE_STANDARD)Stack->Parameters.QueryInterface.Interface;

                *Interface = Extension->Parent->BusInterface;
                if (Interface->InterfaceReference)
                    Interface->InterfaceReference(Interface->Context);
                Status = STATUS_SUCCESS;
            }
            break;

        case IRP_MN_QUERY_DEVICE_RELATIONS:
            if (Stack->Parameters.QueryDeviceRelations.Type == TargetDeviceRelation)
            {
                PDEVICE_RELATIONS Relations = ExAllocatePoolWithTag(PagedPool, sizeof(*Relations), QCOM_DWC3_TAG);

                if (!Relations)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    break;
                }
                Relations->Count = 1;
                Relations->Objects[0] = DeviceObject;
                ObReferenceObject(DeviceObject);
                Irp->IoStatus.Information = (ULONG_PTR)Relations;
                Status = STATUS_SUCCESS;
            }
            break;

        case IRP_MN_START_DEVICE:
        case IRP_MN_STOP_DEVICE:
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            Status = STATUS_SUCCESS;
            if (!Extension->Parent || !Extension->Parent->ChildReported)
            {
                Irp->IoStatus.Status = Status;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
                if (Extension->Parent)
                    Extension->Parent->Child = NULL;
                IoDeleteDevice(DeviceObject);
                return Status;
            }
            break;

        default:
            break;
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS
QcomDwc3FdoPnp(_In_ PDEVICE_OBJECT DeviceObject, _Inout_ PIRP Irp)
{
    PQCOM_DWC3_EXTENSION Extension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = IoForwardIrpSynchronously(Extension->LowerDevice, Irp) ? Irp->IoStatus.Status
                                                                             : STATUS_UNSUCCESSFUL;
            if (NT_SUCCESS(Status))
                Status = QcomDwc3QueryBusInterface(Extension);
            if (NT_SUCCESS(Status))
                Status = QcomDwc3PowerUp(Extension);
            if (NT_SUCCESS(Status))
                Status = QcomDwc3CreateChild(Extension);
            if (NT_SUCCESS(Status))
                IoInvalidateDeviceRelations(Extension->PhysicalDevice, BusRelations);
            else
                DPRINT1("qcomdwc3: start failed 0x%08lx\n", Status);
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;

        case IRP_MN_QUERY_DEVICE_RELATIONS:
            if (Stack->Parameters.QueryDeviceRelations.Type == BusRelations)
            {
                PDEVICE_RELATIONS Previous = (PDEVICE_RELATIONS)Irp->IoStatus.Information;
                PDEVICE_RELATIONS Relations;
                ULONG Count = Previous ? Previous->Count : 0;
                ULONG Extra = (Extension->Child && Extension->ChildReported) ? 1 : 0;

                Relations = ExAllocatePoolWithTag(PagedPool,
                                                  FIELD_OFFSET(DEVICE_RELATIONS, Objects[Count + Extra + 1]),
                                                  QCOM_DWC3_TAG);
                if (!Relations)
                {
                    Irp->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
                    IoCompleteRequest(Irp, IO_NO_INCREMENT);
                    return STATUS_INSUFFICIENT_RESOURCES;
                }
                Relations->Count = Count;
                if (Count)
                    RtlCopyMemory(Relations->Objects, Previous->Objects, Count * sizeof(PDEVICE_OBJECT));
                if (Extra)
                {
                    Relations->Objects[Relations->Count++] = Extension->Child;
                    ObReferenceObject(Extension->Child);
                }
                if (Previous)
                    ExFreePool(Previous);
                Irp->IoStatus.Information = (ULONG_PTR)Relations;
                Irp->IoStatus.Status = STATUS_SUCCESS;
            }
            break;

        case IRP_MN_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Extension->LowerDevice, Irp);
            Extension->ChildReported = FALSE;
            if (Extension->Child)
            {
                PQCOM_DWC3_EXTENSION ChildExtension = Extension->Child->DeviceExtension;

                ChildExtension->Parent = NULL;
                IoDeleteDevice(Extension->Child);
                Extension->Child = NULL;
            }
            if (Extension->BusInterfaceValid && Extension->BusInterface.InterfaceDereference)
                Extension->BusInterface.InterfaceDereference(Extension->BusInterface.Context);
            IoDetachDevice(Extension->LowerDevice);
            IoDeleteDevice(DeviceObject);
            return Status;

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        default:
            break;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Extension->LowerDevice, Irp);
}

static NTSTATUS NTAPI
QcomDwc3DispatchPnp(_In_ PDEVICE_OBJECT DeviceObject, _Inout_ PIRP Irp)
{
    PQCOM_DWC3_EXTENSION Extension = DeviceObject->DeviceExtension;

    if (Extension->Type == QCOM_DWC3_PDO)
        return QcomDwc3ChildPnp(DeviceObject, Irp);
    return QcomDwc3FdoPnp(DeviceObject, Irp);
}

static NTSTATUS NTAPI
QcomDwc3DispatchPower(_In_ PDEVICE_OBJECT DeviceObject, _Inout_ PIRP Irp)
{
    PQCOM_DWC3_EXTENSION Extension = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    PoStartNextPowerIrp(Irp);
    if (Extension->Type == QCOM_DWC3_PDO)
    {
        Status = STATUS_SUCCESS;
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Extension->LowerDevice, Irp);
}

static NTSTATUS NTAPI
QcomDwc3DispatchOther(_In_ PDEVICE_OBJECT DeviceObject, _Inout_ PIRP Irp)
{
    PQCOM_DWC3_EXTENSION Extension = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    if (Extension->Type == QCOM_DWC3_PDO)
    {
        UCHAR MajorFunction = IoGetCurrentIrpStackLocation(Irp)->MajorFunction;

        /* Nothing below answers a control request, and its sender takes the status it came with for success */
        if (MajorFunction == IRP_MJ_DEVICE_CONTROL || MajorFunction == IRP_MJ_INTERNAL_DEVICE_CONTROL)
            Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        Status = Irp->IoStatus.Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Extension->LowerDevice, Irp);
}

static NTSTATUS NTAPI
QcomDwc3AddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PQCOM_DWC3_EXTENSION Extension;
    PDEVICE_OBJECT Fdo;
    NTSTATUS Status;

    Status = IoCreateDevice(DriverObject, sizeof(QCOM_DWC3_EXTENSION), NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &Fdo);
    if (!NT_SUCCESS(Status))
        return Status;
    Extension = Fdo->DeviceExtension;
    RtlZeroMemory(Extension, sizeof(*Extension));
    Extension->Type = QCOM_DWC3_FDO;
    Extension->Self = Fdo;
    Extension->PhysicalDevice = PhysicalDeviceObject;
    Extension->LowerDevice = IoAttachDeviceToDeviceStack(Fdo, PhysicalDeviceObject);
    if (!Extension->LowerDevice)
    {
        IoDeleteDevice(Fdo);
        return STATUS_NO_SUCH_DEVICE;
    }
    Fdo->Flags |= DO_POWER_PAGABLE;
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    ULONG Index;

    UNREFERENCED_PARAMETER(RegistryPath);
    for (Index = 0; Index <= IRP_MJ_MAXIMUM_FUNCTION; ++Index)
        DriverObject->MajorFunction[Index] = QcomDwc3DispatchOther;
    DriverObject->MajorFunction[IRP_MJ_PNP] = QcomDwc3DispatchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = QcomDwc3DispatchPower;
    DriverObject->DriverExtension->AddDevice = QcomDwc3AddDevice;
    return STATUS_SUCCESS;
}
