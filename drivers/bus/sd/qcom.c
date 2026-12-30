/*
 * PROJECT:     LiberNT SD/SDIO/eMMC Bus Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Qualcomm SDM670 eMMC host support
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "sdbus.h"
#include "hardware.h"
#include <libernt/drivers/fdtdrv.h>

#define NDEBUG
#include <debug.h>

/* Clock controller: branches, and the generator of the card clock */
#define GCC_SDCC1_CORE              0x26004
#define GCC_SDCC1_REGISTERS         0x26008
#define GCC_SDCC1_CRYPTO            0x2600c
#define GCC_SDCC1_SOURCE            0x26028
#define GCC_AGGREGATE_BUS           0x82024
#define GCC_PLL6_MODE               0x13000
#define GCC_PLL_LOCKED              0x80000000UL
#define GCC_PLL_VOTES               0x52000
#define GCC_PLL6_VOTE               0x00000040UL
#define GCC_LAST_REGISTER           GCC_AGGREGATE_BUS
#define GCC_BRANCH_ENABLE           0x00000001UL
#define GCC_BRANCH_OFF              0x80000000UL
#define GCC_SOURCE_CONFIG           0x04
#define GCC_SOURCE_UPDATE           0x00000001UL
#define GCC_SOURCE_CONFIG_MASK      0x0010371fUL
/* PLL 6 runs at 384 MHz. The divider field holds 2 * divider - 1 */
#define GCC_SOURCE_CRYSTAL          0x00000000UL
#define GCC_SOURCE_PLL6_BY_2        0x00000203UL
#define QCOM_CORE_KHZ               192000

/* Registers of the host after the standard ones, version 5 layout */
#define QCOM_DLL_CONFIG             0x200
#define QCOM_DLL_POWER_DOWN         0x20000000UL
#define QCOM_DLL_RESET              0x40000000UL
#define QCOM_VENDOR                 0x20c
#define QCOM_VENDOR_DEFAULT         0x00000a9cUL
#define QCOM_VENDOR_PAD_SWITCH      0x00008000UL
#define QCOM_VENDOR_PAD_1V8         0x00010000UL
#define QCOM_POWER_STATUS           0x240
#define QCOM_POWER_MASK             0x244
#define QCOM_POWER_CLEAR            0x248
#define QCOM_POWER_ANSWER           0x24c
#define QCOM_POWER_REQUESTS         0x0000000fUL
#define QCOM_POWER_BUS_REQUESTS     0x00000003UL
#define QCOM_POWER_BUS_DONE         0x00000001UL
#define QCOM_POWER_LEVEL_DONE       0x00000004UL
#define QCOM_REGISTERS_END          0x250

static ULONG
SdBusQcomRead(_In_ PUCHAR Base, _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Base + Offset));
}

static VOID
SdBusQcomWrite(_In_ PUCHAR Base, _In_ ULONG Offset, _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Base + Offset), Value);
}

/* Waits until the bits in Mask read as Value */
static BOOLEAN
SdBusQcomWait(_In_ PUCHAR Base, _In_ ULONG Offset, _In_ ULONG Mask, _In_ ULONG Value)
{
    ULONG Loops;

    for (Loops = 0; Loops < 500; ++Loops)
    {
        if ((SdBusQcomRead(Base, Offset) & Mask) == Value)
            return TRUE;
        KeStallExecutionProcessor(2);
    }
    return FALSE;
}

static BOOLEAN
SdBusQcomSetSource(_In_ PUCHAR Gcc, _In_ ULONG Source)
{
    ULONG Config = SdBusQcomRead(Gcc, GCC_SDCC1_SOURCE + GCC_SOURCE_CONFIG) & ~GCC_SOURCE_CONFIG_MASK;

    SdBusQcomWrite(Gcc, GCC_SDCC1_SOURCE + GCC_SOURCE_CONFIG, Config | Source);
    SdBusQcomWrite(Gcc, GCC_SDCC1_SOURCE, SdBusQcomRead(Gcc, GCC_SDCC1_SOURCE) | GCC_SOURCE_UPDATE);
    if (SdBusQcomWait(Gcc, GCC_SDCC1_SOURCE, GCC_SOURCE_UPDATE, 0))
        return TRUE;
    DPRINT1("SdBusQcomSetSource: the clock generator does not take %lx\n", Source);
    return FALSE;
}

static NTSTATUS
SdBusQcomStartClocks(_In_ PUCHAR Gcc)
{
    static const ULONG Branches[] = { GCC_AGGREGATE_BUS, GCC_SDCC1_REGISTERS, GCC_SDCC1_CRYPTO, GCC_SDCC1_CORE };
    ULONG Index;

    /* The PLL runs while any processor votes for it. The generator only changes to a source that runs. */
    SdBusQcomWrite(Gcc, GCC_PLL_VOTES, SdBusQcomRead(Gcc, GCC_PLL_VOTES) | GCC_PLL6_VOTE);
    if (!SdBusQcomWait(Gcc, GCC_PLL6_MODE, GCC_PLL_LOCKED, GCC_PLL_LOCKED))
    {
        DPRINT1("SdBusQcomStartClocks: PLL 6 does not lock, mode %lx\n", SdBusQcomRead(Gcc, GCC_PLL6_MODE));
        return STATUS_IO_TIMEOUT;
    }
    /* The crystal comes first: it ends a change that the boot loader left unfinished */
    if (!SdBusQcomSetSource(Gcc, GCC_SOURCE_CRYSTAL) || !SdBusQcomSetSource(Gcc, GCC_SOURCE_PLL6_BY_2))
        return STATUS_IO_TIMEOUT;
    for (Index = 0; Index < RTL_NUMBER_OF(Branches); ++Index)
    {
        SdBusQcomWrite(Gcc, Branches[Index], SdBusQcomRead(Gcc, Branches[Index]) | GCC_BRANCH_ENABLE);
        if (!SdBusQcomWait(Gcc, Branches[Index], GCC_BRANCH_OFF, 0))
        {
            DPRINT1("SdBusQcomStartClocks: clock %lx stays off\n", Branches[Index]);
            return STATUS_IO_TIMEOUT;
        }
    }
    return STATUS_SUCCESS;
}

/*
 * The host asks for power and I/O voltage changes and holds a reset until it has an answer. The board keeps both supplies
 * on at all times. Their interrupt is not connected, the driver asks where a request can come.
 */
static VOID
SdBusQcomAnswerPowerRequests(_In_ PFDO_EXTENSION FdoExtension)
{
    PUCHAR Registers = FdoExtension->RegisterBase;
    ULONG Requests = SdBusQcomRead(Registers, QCOM_POWER_STATUS) & QCOM_POWER_REQUESTS;
    ULONG Answer = 0;

    if (!Requests)
        return;
    if (Requests & QCOM_POWER_BUS_REQUESTS)
        Answer |= QCOM_POWER_BUS_DONE;
    if (Requests & ~QCOM_POWER_BUS_REQUESTS)
        Answer |= QCOM_POWER_LEVEL_DONE;
    SdBusQcomWrite(Registers, QCOM_POWER_CLEAR, Requests);
    if (!SdBusQcomWait(Registers, QCOM_POWER_STATUS, Requests, 0))
        DPRINT1("SdBusQcomAnswerPowerRequests: requests %lx stay\n", Requests);
    SdBusQcomWrite(Registers, QCOM_POWER_ANSWER, Answer);
}

static VOID
SdBusQcomInitializeController(_In_ PFDO_EXTENSION FdoExtension)
{
    PUCHAR Registers = FdoExtension->RegisterBase;

    ASSERT(FdoExtension->RegisterLength >= QCOM_REGISTERS_END);
    SdBusQcomWrite(Registers, QCOM_POWER_MASK, 0);
    SdBusQcomAnswerPowerRequests(FdoExtension);
    /* The I/O supply is fixed at 1.8 V */
    SdBusQcomWrite(Registers, QCOM_VENDOR, QCOM_VENDOR_DEFAULT | QCOM_VENDOR_PAD_SWITCH | QCOM_VENDOR_PAD_1V8);
    /* Up to 100 MHz the delay line is not used */
    SdBusQcomWrite(Registers, QCOM_DLL_CONFIG, SdBusQcomRead(Registers, QCOM_DLL_CONFIG) | QCOM_DLL_RESET);
    SdBusQcomWrite(Registers, QCOM_DLL_CONFIG, SdBusQcomRead(Registers, QCOM_DLL_CONFIG) | QCOM_DLL_POWER_DOWN);
}

static VOID
SdBusQcomGetSlotCapabilities(_In_ PFDO_EXTENSION FdoExtension, _Inout_ PULONG Capabilities,
                             _Inout_ PULONG Capabilities2)
{
    UNREFERENCED_PARAMETER(FdoExtension);

    /* The register leaves out what the board can do */
    *Capabilities &= ~(SDHCI_CAP_BASE_CLK_MASK | SDHCI_CAP_VOLTAGE_330 | SDHCI_CAP_VOLTAGE_180 | SDHCI_CAP_SLOT_TYPE_MASK);
    *Capabilities |= ((QCOM_CORE_KHZ / 1000) << SDHCI_CAP_BASE_CLK_SHIFT) | SDHCI_CAP_VOLTAGE_300 | SDHCI_CAP_8BIT_SUPPORT |
                     SDHCI_CAP_SLOT_TYPE_EMBEDDED;
    /* TODO: HS200 and HS400 need the delay line and its tuning */
    *Capabilities2 &= ~(SDHCI_CAP2_SDR50_SUPPORT | SDHCI_CAP2_SDR104_SUPPORT | SDHCI_CAP2_DDR50_SUPPORT |
                        SDHCI_CAP2_HS400_SUPPORT);
}

static ULONG
SdBusQcomGetBaseClock(_In_ PFDO_EXTENSION FdoExtension)
{
    UNREFERENCED_PARAMETER(FdoExtension);
    return QCOM_CORE_KHZ;
}

static VOID
SdBusQcomRelease(_In_ PFDO_EXTENSION FdoExtension)
{
    ExFreePoolWithTag(FdoExtension->HardwareExtension, TAG_SDBUS);
    FdoExtension->HardwareExtension = NULL;
}

static const SDBUS_HARDWARE_OPS SdBusQcomOps =
{
    SdBusQcomRelease,
    SdBusQcomInitializeController,
    NULL,
    NULL,
    NULL,
    NULL,
    SdBusQcomGetSlotCapabilities,
    SdBusQcomGetBaseClock,
    NULL,
    SdBusQcomAnswerPowerRequests
};

/*
 * The same chip holds the phone's boot loaders and radio calibration, and some of those partitions look like ordinary
 * volumes. "libernt,writable-sectors" lists pairs of first sector and sector count; without it nothing can be written.
 */
static VOID
SdBusQcomReadWriteRanges(_In_ PFDT_DRIVER_TREE Tree, _Inout_ PFDO_EXTENSION FdoExtension)
{
    const VOID *Value;
    ULONG64 First, Count;
    ULONG Length, Index;

    ASSERT(FdoExtension->WriteFence);
    ASSERT(FdoExtension->WriteRangeCount == 0);
    Value = FdtGetProperty(&Tree->Fdt, Tree->Node, "libernt,writable-sectors", &Length);
    if (!Value || !Length || Length % (2 * sizeof(ULONG)) ||
        Length / (2 * sizeof(ULONG)) > RTL_NUMBER_OF(FdoExtension->WriteRanges))
    {
        DPRINT1("SdBusQcomReadWriteRanges: no valid list of writable sectors, the eMMC is read-only\n");
        return;
    }
    for (Index = 0; Index < Length / (2 * sizeof(ULONG)); ++Index)
    {
        if (!FdtReadCells(Value, Length, Index * 2, 1, &First) || !FdtReadCells(Value, Length, Index * 2 + 1, 1, &Count))
        {
            FdoExtension->WriteRangeCount = 0;
            return;
        }
        FdoExtension->WriteRanges[Index].FirstSector = First;
        FdoExtension->WriteRanges[Index].SectorCount = Count;
        FdoExtension->WriteRangeCount = Index + 1;
        DPRINT1("SdBusQcomReadWriteRanges: sectors %I64u to %I64u can be written\n", First, First + Count - 1);
    }
}

NTSTATUS
SdBusQcomAttach(_In_ PFDO_EXTENSION FdoExtension)
{
    PSDBUS_HARDWARE_EXTENSION Extension;
    FDT_DRIVER_TREE Tree;
    ULONG64 Phandle;
    ULONG Length, Node, Size = 0;
    const VOID *Clocks;
    PUCHAR Gcc = NULL;
    NTSTATUS Status;

    /* First of all, so that no failure below leaves the chip open */
    FdoExtension->WriteFence = TRUE;
    FdoExtension->WriteRangeCount = 0;

    if (FdoExtension->RegisterLength < QCOM_REGISTERS_END)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Status = FdtDriverOpen(FdoExtension->PhysicalDevice, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    Clocks = FdtGetProperty(&Tree.Fdt, Tree.Node, "clocks", &Length);
    if (Clocks && FdtReadCells(Clocks, Length, 0, 1, &Phandle))
    {
        Node = FdtDriverFindPhandle(&Tree, (ULONG)Phandle);
        if (Node != FDT_NO_NODE)
            Gcc = FdtDriverMapReg(&Tree, Node, 0, NULL, &Size);
    }
    if (Gcc && Size >= GCC_LAST_REGISTER + sizeof(ULONG))
        Status = SdBusQcomStartClocks(Gcc);
    if (Gcc)
        MmUnmapIoSpace(Gcc, Size);
    if (NT_SUCCESS(Status))
        Status = FdtDriverPassStreams(&Tree, Tree.Node);
    if (NT_SUCCESS(Status))
        SdBusQcomReadWriteRanges(&Tree, FdoExtension);
    FdtDriverClose(&Tree);
    if (!NT_SUCCESS(Status))
        return Status;

    Extension = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Extension), TAG_SDBUS);
    if (!Extension)
        return STATUS_INSUFFICIENT_RESOURCES;
    Extension->Ops = &SdBusQcomOps;
    FdoExtension->HardwareExtension = Extension;
    FdoExtension->Adma2ViaAdapter = TRUE;
    /* Every read of the port gives the first word of the block again */
    FdoExtension->NoDataPort = TRUE;
    SdBusProtectedRegister(FdoExtension);
    return STATUS_SUCCESS;
}
