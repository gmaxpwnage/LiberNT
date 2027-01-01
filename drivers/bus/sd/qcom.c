/*
 * PROJECT:     LiberNT SD/SDIO/eMMC Bus Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Qualcomm SDM670 eMMC host support
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "sdbus.h"
#include "hardware.h"
#include <libernt/drivers/fdtdrv.h>
#include <libernt/drivers/sdm670power.h>

#define NDEBUG
#include <debug.h>

/* Clock controller: branches, and the generator of the card clock */
#define GCC_SDCC1_CORE              0x26004
#define GCC_SDCC1_REGISTERS         0x26008
#define GCC_SDCC1_CRYPTO            0x2600c
#define GCC_SDCC1_CRYPTO_SOURCE     0x26010
#define GCC_SDCC1_SOURCE            0x26028
#define GCC_AGGREGATE_BUS           0x82024
#define GCC_PLL0_MODE               0x00000
#define GCC_PLL6_MODE               0x13000
#define GCC_PLL_LOCKED              0x80000000UL
#define GCC_PLL_VOTES               0x52000
#define GCC_PLL0_VOTE               0x00000001UL
#define GCC_PLL6_VOTE               0x00000040UL
#define GCC_LAST_REGISTER           GCC_AGGREGATE_BUS
#define GCC_BRANCH_ENABLE           0x00000001UL
#define GCC_BRANCH_OFF              0x80000000UL
#define GCC_SOURCE_CONFIG           0x04
#define GCC_SOURCE_UPDATE           0x00000001UL
#define GCC_SOURCE_CONFIG_MASK      0x0010371fUL
/* PLL 0 runs at 600 MHz, PLL 6 at 384 MHz. The divider field holds 2 * divider - 1 */
#define GCC_SOURCE_CRYSTAL          0x00000000UL
#define GCC_SOURCE_PLL0_BY_2        0x00000103UL
#define GCC_SOURCE_PLL6             0x00000201UL
#define GCC_SOURCE_PLL6_BY_2        0x00000203UL
#define QCOM_CORE_KHZ               192000
/* Above this speed the host samples with its delay line, below it with the clock that comes back from the pad */
#define QCOM_DELAY_LINE_KHZ         100000

/* Supplies of the clocks above 100 MHz, as levels from the command database of the chip. qcmodem goes back to the same levels. */
#define QCOM_POWER_REQUESTS_INDEX   2
#define QCOM_POWER_REQUESTS_SPAN    0x1100
#define QCOM_SUPPLY_MX              0x30010
#define QCOM_SUPPLY_MX_NORMAL       3
#define QCOM_SUPPLY_CX              0x30000
#define QCOM_SUPPLY_CX_NORMAL       6

/* Registers of the host after the standard ones, version 5 layout */
#define QCOM_DLL_CONFIG             0x200
#define QCOM_DLL_ENABLE             0x00010000UL
#define QCOM_DLL_RECOVERY           0x00020000UL
#define QCOM_DLL_OUTPUT             0x00040000UL
#define QCOM_DLL_FIXED_PHASE        0x00080000UL
#define QCOM_DLL_PHASE_SHIFT        20
#define QCOM_DLL_PHASE_MASK         0x00f00000UL
#define QCOM_DLL_SPEED_MASK         0x07000000UL    /* All set: 187 to 200 MHz */
#define QCOM_DLL_POWER_DOWN         0x20000000UL
#define QCOM_DLL_RESET              0x40000000UL
#define QCOM_DLL_STATUS             0x208
#define QCOM_DLL_LOCKED             0x00000080UL
#define QCOM_DLL_STROBE_LOCKED      0x00000800UL
#define QCOM_VENDOR                 0x20c
#define QCOM_VENDOR_DEFAULT         0x00000a9cUL
#define QCOM_VENDOR_POWER_SAVE      0x00000002UL
#define QCOM_VENDOR_CLOCK_MASK      0x00000300UL
#define QCOM_VENDOR_CLOCK           0x00000200UL
#define QCOM_VENDOR_CLOCK_BY_2      0x00000300UL
#define QCOM_VENDOR_MODE_MASK       0x003c0000UL
#define QCOM_VENDOR_MODE_HS400      0x00340000UL
#define QCOM_VENDOR_PAD_SWITCH      0x00008000UL
#define QCOM_VENDOR_PAD_1V8         0x00010000UL
#define QCOM_STROBE                 0x224
#define QCOM_STROBE_FOR_COMMANDS    0x00000002UL
#define QCOM_POWER_STATUS           0x240
#define QCOM_POWER_MASK             0x244
#define QCOM_POWER_CLEAR            0x248
#define QCOM_POWER_ANSWER           0x24c
#define QCOM_POWER_REQUESTS         0x0000000fUL
#define QCOM_POWER_BUS_REQUESTS     0x00000003UL
#define QCOM_POWER_BUS_DONE         0x00000001UL
#define QCOM_POWER_LEVEL_DONE       0x00000004UL
#define QCOM_DLL_CONFIG2            0x254
#define QCOM_DLL_STROBE_CALIBRATE   0x00000001UL
#define QCOM_DLL_CYCLES_SHIFT       10
#define QCOM_DLL_CYCLES_MASK        0x0003fc00UL
#define QCOM_DLL_LONG_COUNT         0x00040000UL
#define QCOM_DLL_CLOCK_OFF          0x00200000UL
#define QCOM_STROBE_DELAY           0x25c
#define QCOM_STROBE_DELAY_DEFAULT   0x80040873UL
#define QCOM_VERSION                0x318
#define QCOM_REGISTERS_END          0x31c

#define QCOM_PHASES                 16
#define QCOM_TUNING_ROUNDS          5

typedef struct _SDBUS_QCOM_EXTENSION
{
    SDBUS_HARDWARE_EXTENSION Header;
    PUCHAR Gcc;
    ULONG GccSize;
    ULONG Source;               /* Of the card clock */
    ULONG StrobeDelay;
    BOOLEAN Hs200Allowed;
    BOOLEAN Hs400Allowed;
    BOOLEAN Hs400;
} SDBUS_QCOM_EXTENSION, *PSDBUS_QCOM_EXTENSION;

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

static VOID
SdBusQcomUpdate(_In_ PUCHAR Base, _In_ ULONG Offset, _In_ ULONG Clear, _In_ ULONG Set)
{
    SdBusQcomWrite(Base, Offset, (SdBusQcomRead(Base, Offset) & ~Clear) | Set);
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
SdBusQcomSetSource(_In_ PUCHAR Gcc, _In_ ULONG Generator, _In_ ULONG Source)
{
    SdBusQcomUpdate(Gcc, Generator + GCC_SOURCE_CONFIG, GCC_SOURCE_CONFIG_MASK, Source);
    SdBusQcomUpdate(Gcc, Generator, 0, GCC_SOURCE_UPDATE);
    if (SdBusQcomWait(Gcc, Generator, GCC_SOURCE_UPDATE, 0))
        return TRUE;
    DPRINT1("SdBusQcomSetSource: the clock generator %lx does not take %lx\n", Generator, Source);
    return FALSE;
}

static NTSTATUS
SdBusQcomStartClocks(_In_ PUCHAR Gcc)
{
    static const ULONG Branches[] = { GCC_AGGREGATE_BUS, GCC_SDCC1_REGISTERS, GCC_SDCC1_CRYPTO, GCC_SDCC1_CORE };
    ULONG Index;

    /* The PLL runs while any processor votes for it. The generator only changes to a source that runs. */
    SdBusQcomUpdate(Gcc, GCC_PLL_VOTES, 0, GCC_PLL6_VOTE);
    if (!SdBusQcomWait(Gcc, GCC_PLL6_MODE, GCC_PLL_LOCKED, GCC_PLL_LOCKED))
    {
        DPRINT1("SdBusQcomStartClocks: PLL 6 does not lock, mode %lx\n", SdBusQcomRead(Gcc, GCC_PLL6_MODE));
        return STATUS_IO_TIMEOUT;
    }
    /* The crystal comes first: it ends a change that the boot loader left unfinished */
    if (!SdBusQcomSetSource(Gcc, GCC_SDCC1_SOURCE, GCC_SOURCE_CRYSTAL) ||
        !SdBusQcomSetSource(Gcc, GCC_SDCC1_SOURCE, GCC_SOURCE_PLL6_BY_2))
    {
        return STATUS_IO_TIMEOUT;
    }
    for (Index = 0; Index < RTL_NUMBER_OF(Branches); ++Index)
    {
        SdBusQcomUpdate(Gcc, Branches[Index], 0, GCC_BRANCH_ENABLE);
        if (!SdBusQcomWait(Gcc, Branches[Index], GCC_BRANCH_OFF, 0))
        {
            DPRINT1("SdBusQcomStartClocks: clock %lx stays off\n", Branches[Index]);
            return STATUS_IO_TIMEOUT;
        }
    }
    return STATUS_SUCCESS;
}

/* HS200 and HS400 run clocks that need the normal level of the supplies. The boot loader may leave them lower. */
static NTSTATUS
SdBusQcomRaiseSupplies(_In_ PFDT_DRIVER_TREE Tree)
{
    const VOID *Domain;
    ULONG64 Phandle;
    ULONG Length, Node, Size = 0;
    PUCHAR Requests = NULL;
    NTSTATUS Status;

    Domain = FdtGetProperty(&Tree->Fdt, Tree->Node, "power-domains", &Length);
    if (!Domain || !FdtReadCells(Domain, Length, 0, 1, &Phandle))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Node = FdtDriverFindPhandle(Tree, (ULONG)Phandle);
    if (Node != FDT_NO_NODE)
        Node = FdtDriverFindParentNode(Tree, Node);
    if (Node != FDT_NO_NODE)
        Requests = FdtDriverMapReg(Tree, Node, QCOM_POWER_REQUESTS_INDEX, NULL, &Size);
    if (!Requests)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    if (Size >= QCOM_POWER_REQUESTS_SPAN)
        Status = Sdm670RequestPower(Requests, QCOM_SUPPLY_MX, QCOM_SUPPLY_MX_NORMAL);
    if (NT_SUCCESS(Status))
        Status = Sdm670RequestPower(Requests, QCOM_SUPPLY_CX, QCOM_SUPPLY_CX_NORMAL);
    MmUnmapIoSpace(Requests, Size);
    return Status;
}

/* All data passes the crypto block, also without encryption. The boot loader leaves its clock at the 19.2 MHz of the crystal. */
static NTSTATUS
SdBusQcomRaiseCryptoClock(_In_ PUCHAR Gcc)
{
    SdBusQcomUpdate(Gcc, GCC_PLL_VOTES, 0, GCC_PLL0_VOTE);
    if (!SdBusQcomWait(Gcc, GCC_PLL0_MODE, GCC_PLL_LOCKED, GCC_PLL_LOCKED) ||
        !SdBusQcomSetSource(Gcc, GCC_SDCC1_CRYPTO_SOURCE, GCC_SOURCE_PLL0_BY_2))
    {
        return STATUS_IO_TIMEOUT;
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
SdBusQcomStopDelayLine(_In_ PUCHAR Registers)
{
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG, 0, QCOM_DLL_RESET);
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG, 0, QCOM_DLL_POWER_DOWN);
}

/* For a card clock of 200 MHz */
static NTSTATUS
SdBusQcomStartDelayLine(_In_ PUCHAR Registers)
{
    ULONG Cycles;

    /* The delay line follows the clock, which must not pause */
    SdBusQcomUpdate(Registers, QCOM_VENDOR, QCOM_VENDOR_POWER_SAVE, 0);

    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG, QCOM_DLL_OUTPUT, 0);
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG2, 0, QCOM_DLL_CLOCK_OFF);
    SdBusQcomStopDelayLine(Registers);
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG, 0, QCOM_DLL_SPEED_MASK);

    /* Clock cycles in 4 or 8 cycles of the 19.2 MHz crystal, rounded */
    Cycles = (SdBusQcomRead(Registers, QCOM_DLL_CONFIG2) & QCOM_DLL_LONG_COUNT) ? 83 : 42;
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG2, QCOM_DLL_CYCLES_MASK, Cycles << QCOM_DLL_CYCLES_SHIFT);
    KeStallExecutionProcessor(5);

    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG, QCOM_DLL_RESET, 0);
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG, QCOM_DLL_POWER_DOWN, 0);
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG2, QCOM_DLL_CLOCK_OFF, 0);
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG, 0, QCOM_DLL_ENABLE);
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG, 0, QCOM_DLL_OUTPUT);
    if (SdBusQcomWait(Registers, QCOM_DLL_STATUS, QCOM_DLL_LOCKED, QCOM_DLL_LOCKED))
        return STATUS_SUCCESS;
    DPRINT1("SdBusQcomStartDelayLine: no lock, status %lx\n", SdBusQcomRead(Registers, QCOM_DLL_STATUS));
    return STATUS_IO_TIMEOUT;
}

static NTSTATUS
SdBusQcomSetPhase(_In_ PUCHAR Registers, _In_ ULONG Phase)
{
    /* The field takes a code in which neighbours differ in one bit */
    ULONG Code = Phase ^ (Phase >> 1);

    ASSERT(Phase < QCOM_PHASES);

    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG, QCOM_DLL_RECOVERY | QCOM_DLL_OUTPUT,
                    QCOM_DLL_FIXED_PHASE | QCOM_DLL_ENABLE);
    if (!SdBusQcomWait(Registers, QCOM_DLL_CONFIG, QCOM_DLL_OUTPUT, 0))
        return STATUS_IO_TIMEOUT;
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG, QCOM_DLL_PHASE_MASK, Code << QCOM_DLL_PHASE_SHIFT);
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG, 0, QCOM_DLL_OUTPUT);
    if (!SdBusQcomWait(Registers, QCOM_DLL_CONFIG, QCOM_DLL_OUTPUT, QCOM_DLL_OUTPUT))
        return STATUS_IO_TIMEOUT;
    return STATUS_SUCCESS;
}

/* Three quarters into the longest run of good phases, where phase 0 follows phase 15. Good has one bit for each phase. */
static ULONG
SdBusQcomChoosePhase(_In_ ULONG Good)
{
    ULONG First, Length, BestFirst = 0, BestLength = 0;

    ASSERT(Good != 0 && Good < (1UL << QCOM_PHASES));

    for (First = 0; First < QCOM_PHASES; ++First)
    {
        for (Length = 0; Length < QCOM_PHASES && (Good & (1UL << ((First + Length) % QCOM_PHASES))); ++Length)
            ;
        if (Length > BestLength)
        {
            BestFirst = First;
            BestLength = Length;
        }
    }
    Length = BestLength * 3 / 4;
    return (BestFirst + (Length ? Length - 1 : 0)) % QCOM_PHASES;
}

static NTSTATUS
SdBusQcomTune(_In_ PFDO_EXTENSION FdoExtension)
{
    PUCHAR Registers = FdoExtension->RegisterBase;
    ULONG Round, Phase, Good = 0;
    NTSTATUS Status;

    /* A round without any bad phase did not find the edge, which makes its choice a guess */
    for (Round = 0; Round < QCOM_TUNING_ROUNDS && (Good == 0 || Good == (1UL << QCOM_PHASES) - 1); ++Round)
    {
        Good = 0;
        Status = SdBusQcomStartDelayLine(Registers);
        if (!NT_SUCCESS(Status))
            return Status;
        for (Phase = 0; Phase < QCOM_PHASES; ++Phase)
        {
            Status = SdBusQcomSetPhase(Registers, Phase);
            if (!NT_SUCCESS(Status))
                return Status;
            if (NT_SUCCESS(SdBusReadTuningBlock(FdoExtension)))
                Good |= 1UL << Phase;
        }
    }
    if (!Good)
    {
        DPRINT1("SdBusQcomTune: no phase works\n");
        return STATUS_SD_TUNING_FAILED;
    }
    Phase = SdBusQcomChoosePhase(Good);
    DPRINT1("SdBusQcomTune: phases %04lx work, using %lu\n", Good, Phase);
    return SdBusQcomSetPhase(Registers, Phase);
}

/* With enhanced strobe the card sends a clock along with data and answers. This sets the delay of that clock. */
static NTSTATUS
SdBusQcomCalibrateStrobe(_In_ PFDO_EXTENSION FdoExtension)
{
    PSDBUS_QCOM_EXTENSION Extension = (PSDBUS_QCOM_EXTENSION)FdoExtension->HardwareExtension;
    PUCHAR Registers = FdoExtension->RegisterBase;
    NTSTATUS Status;

    ASSERT(Extension->Hs400);

    /* Off first: the lock of an earlier calibration says nothing about this one */
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG2, QCOM_DLL_STROBE_CALIBRATE, 0);
    Status = SdBusQcomStartDelayLine(Registers);
    if (!NT_SUCCESS(Status))
        return Status;
    SdBusQcomWrite(Registers, QCOM_STROBE_DELAY, Extension->StrobeDelay);
    SdBusQcomUpdate(Registers, QCOM_STROBE, 0, QCOM_STROBE_FOR_COMMANDS);
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG2, 0, QCOM_DLL_STROBE_CALIBRATE);
    if (SdBusQcomWait(Registers, QCOM_DLL_STATUS, QCOM_DLL_STROBE_LOCKED, QCOM_DLL_STROBE_LOCKED))
        return STATUS_SUCCESS;
    DPRINT1("SdBusQcomCalibrateStrobe: no lock, status %lx\n", SdBusQcomRead(Registers, QCOM_DLL_STATUS));
    return STATUS_IO_TIMEOUT;
}

static VOID
SdBusQcomSelectSource(_In_ PSDBUS_QCOM_EXTENSION Extension, _In_ ULONG Source)
{
    if (Extension->Source != Source && SdBusQcomSetSource(Extension->Gcc, GCC_SDCC1_SOURCE, Source))
        Extension->Source = Source;
}

static VOID
SdBusQcomPrepareClock(_In_ PFDO_EXTENSION FdoExtension, _In_ ULONG TargetClockKhz)
{
    PSDBUS_QCOM_EXTENSION Extension = (PSDBUS_QCOM_EXTENSION)FdoExtension->HardwareExtension;
    BOOLEAN Fast = TargetClockKhz > QCOM_DELAY_LINE_KHZ;
    USHORT HostControl2;

    ASSERT(!(SdBusReadReg16(FdoExtension, SDHCI_CLOCK_CONTROL) & SDHCI_CLK_SD_CLK_ENABLE));

    /* In HS400 the host makes the card clock from twice its speed */
    SdBusQcomSelectSource(Extension, Fast && Extension->Hs400 ? GCC_SOURCE_PLL6 : GCC_SOURCE_PLL6_BY_2);
    HostControl2 = SdBusReadReg16(FdoExtension, SDHCI_HOST_CONTROL2) & ~SDHCI_HC2_UHS_MODE_MASK;
    if (Fast)
        HostControl2 |= SDHCI_HC2_UHS_SDR104;
    else
        SdBusQcomStopDelayLine(FdoExtension->RegisterBase);
    SdBusWriteReg16(FdoExtension, SDHCI_HOST_CONTROL2, HostControl2);
}

static NTSTATUS
SdBusQcomSetHs400(_In_ PFDO_EXTENSION FdoExtension, _In_ BOOLEAN Enable)
{
    PSDBUS_QCOM_EXTENSION Extension = (PSDBUS_QCOM_EXTENSION)FdoExtension->HardwareExtension;
    PUCHAR Registers = FdoExtension->RegisterBase;
    USHORT ClockControl;
    ULONG Loops;

    if (!Extension->Hs400Allowed)
        return STATUS_NOT_SUPPORTED;

    if (Enable != Extension->Hs400)
    {
        ClockControl = SdBusReadReg16(FdoExtension, SDHCI_CLOCK_CONTROL);
        SdBusWriteReg16(FdoExtension, SDHCI_CLOCK_CONTROL, ClockControl & ~SDHCI_CLK_SD_CLK_ENABLE);
        if (Enable)
        {
            SdBusWriteReg16(FdoExtension, SDHCI_HOST_CONTROL2,
                            SdBusReadReg16(FdoExtension, SDHCI_HOST_CONTROL2) | SDHCI_HC2_V18_SIGNAL_ENABLE);
            for (Loops = 0; Loops < 20 && !(SdBusQcomRead(Registers, QCOM_POWER_STATUS) & QCOM_POWER_REQUESTS); ++Loops)
                KeStallExecutionProcessor(10);
            SdBusQcomAnswerPowerRequests(FdoExtension);
            SdBusQcomUpdate(Registers, QCOM_VENDOR, QCOM_VENDOR_CLOCK_MASK, QCOM_VENDOR_CLOCK_BY_2);
            SdBusQcomUpdate(Registers, QCOM_VENDOR, QCOM_VENDOR_MODE_MASK, QCOM_VENDOR_MODE_HS400);
        }
        else
        {
            SdBusQcomSelectSource(Extension, GCC_SOURCE_PLL6_BY_2);
            SdBusQcomUpdate(Registers, QCOM_VENDOR, QCOM_VENDOR_CLOCK_MASK, QCOM_VENDOR_CLOCK);
            SdBusQcomUpdate(Registers, QCOM_VENDOR, QCOM_VENDOR_MODE_MASK, 0);
            SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG2, QCOM_DLL_STROBE_CALIBRATE, 0);
            SdBusQcomUpdate(Registers, QCOM_STROBE, QCOM_STROBE_FOR_COMMANDS, 0);
        }
        Extension->Hs400 = Enable;
        SdBusWriteReg16(FdoExtension, SDHCI_CLOCK_CONTROL, ClockControl);
    }
    if (Enable && ReadAcquire(&FdoExtension->CurrentClockKhz) > QCOM_DELAY_LINE_KHZ)
        return SdBusQcomCalibrateStrobe(FdoExtension);
    return STATUS_SUCCESS;
}

static VOID
SdBusQcomRestoreTiming(_In_ PFDO_EXTENSION FdoExtension)
{
    PSDBUS_QCOM_EXTENSION Extension = (PSDBUS_QCOM_EXTENSION)FdoExtension->HardwareExtension;
    NTSTATUS Status;

    if (ReadAcquire(&FdoExtension->CurrentClockKhz) <= QCOM_DELAY_LINE_KHZ)
        return;
    Status = Extension->Hs400 ? SdBusQcomCalibrateStrobe(FdoExtension) : SdBusQcomTune(FdoExtension);
    DPRINT1("SdBusQcomRestoreTiming: the delay line is set again: 0x%08lx\n", Status);
}

static VOID
SdBusQcomInitializeController(_In_ PFDO_EXTENSION FdoExtension)
{
    PSDBUS_QCOM_EXTENSION Extension = (PSDBUS_QCOM_EXTENSION)FdoExtension->HardwareExtension;
    PUCHAR Registers = FdoExtension->RegisterBase;

    ASSERT(FdoExtension->RegisterLength >= QCOM_REGISTERS_END);
    SdBusQcomWrite(Registers, QCOM_POWER_MASK, 0);
    SdBusQcomAnswerPowerRequests(FdoExtension);
    /* The I/O supply is fixed at 1.8 V */
    SdBusQcomWrite(Registers, QCOM_VENDOR, QCOM_VENDOR_DEFAULT | QCOM_VENDOR_PAD_SWITCH | QCOM_VENDOR_PAD_1V8);
    SdBusQcomUpdate(Registers, QCOM_DLL_CONFIG2, QCOM_DLL_STROBE_CALIBRATE, 0);
    SdBusQcomUpdate(Registers, QCOM_STROBE, QCOM_STROBE_FOR_COMMANDS, 0);
    SdBusQcomStopDelayLine(Registers);
    Extension->Hs400 = FALSE;
    SdBusQcomSelectSource(Extension, GCC_SOURCE_PLL6_BY_2);
}

static VOID
SdBusQcomGetSlotCapabilities(_In_ PFDO_EXTENSION FdoExtension, _Inout_ PULONG Capabilities,
                             _Inout_ PULONG Capabilities2)
{
    PSDBUS_QCOM_EXTENSION Extension = (PSDBUS_QCOM_EXTENSION)FdoExtension->HardwareExtension;

    /* The register leaves out what the board can do */
    *Capabilities &= ~(SDHCI_CAP_BASE_CLK_MASK | SDHCI_CAP_VOLTAGE_330 | SDHCI_CAP_SLOT_TYPE_MASK);
    *Capabilities |= ((QCOM_CORE_KHZ / 1000) << SDHCI_CAP_BASE_CLK_SHIFT) | SDHCI_CAP_VOLTAGE_300 | SDHCI_CAP_VOLTAGE_180 |
                     SDHCI_CAP_8BIT_SUPPORT | SDHCI_CAP_SLOT_TYPE_EMBEDDED;
    *Capabilities2 &= ~(SDHCI_CAP2_SDR50_SUPPORT | SDHCI_CAP2_SDR104_SUPPORT | SDHCI_CAP2_DDR50_SUPPORT |
                        SDHCI_CAP2_HS400_SUPPORT);
    if (Extension->Hs200Allowed)
        *Capabilities2 |= SDHCI_CAP2_SDR104_SUPPORT;
    if (Extension->Hs400Allowed)
        *Capabilities2 |= SDHCI_CAP2_HS400_SUPPORT;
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
    PSDBUS_QCOM_EXTENSION Extension = (PSDBUS_QCOM_EXTENSION)FdoExtension->HardwareExtension;

    MmUnmapIoSpace(Extension->Gcc, Extension->GccSize);
    ExFreePoolWithTag(Extension, TAG_SDBUS);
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
    SdBusQcomSetHs400,
    SdBusQcomAnswerPowerRequests,
    SdBusQcomPrepareClock,
    SdBusQcomTune,
    SdBusQcomRestoreTiming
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

/* Decides about the speeds above 52 MHz. Without them the eMMC still works. */
static VOID
SdBusQcomAllowFastModes(_In_ PFDT_DRIVER_TREE Tree, _In_ PFDO_EXTENSION FdoExtension,
                        _Inout_ PSDBUS_QCOM_EXTENSION Extension)
{
    ULONG Version = SdBusQcomRead(FdoExtension->RegisterBase, QCOM_VERSION);
    ULONG Length;
    const VOID *Value;
    ULONG64 Delay;
    NTSTATUS Status;

    ASSERT(!Extension->Hs200Allowed && !Extension->Hs400Allowed);

    /* Other versions start the delay line in another way */
    if ((Version >> 28) != 1 || (Version & 0xff) < 0x49 || (Version & 0xff) >= 0x71)
    {
        DPRINT1("SdBusQcomAllowFastModes: host version %lx stays at High Speed\n", Version);
        return;
    }
    Status = SdBusQcomRaiseSupplies(Tree);
    if (NT_SUCCESS(Status))
        Status = SdBusQcomRaiseCryptoClock(Extension->Gcc);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SdBusQcomAllowFastModes: no supply or clock for the fast modes (0x%08lx)\n", Status);
        return;
    }
    Value = FdtGetProperty(&Tree->Fdt, Tree->Node, "qcom,ddr-config", &Length);
    if (Value && FdtReadCells(Value, Length, 0, 1, &Delay))
        Extension->StrobeDelay = (ULONG)Delay;
    Extension->Hs200Allowed = FdtGetProperty(&Tree->Fdt, Tree->Node, "mmc-hs200-1_8v", &Length) != NULL;
    Extension->Hs400Allowed = FdtGetProperty(&Tree->Fdt, Tree->Node, "mmc-hs400-1_8v", &Length) != NULL;
}

NTSTATUS
SdBusQcomAttach(_In_ PFDO_EXTENSION FdoExtension)
{
    PSDBUS_QCOM_EXTENSION Extension;
    FDT_DRIVER_TREE Tree;
    ULONG64 Phandle;
    ULONG Length, Node;
    const VOID *Clocks;
    NTSTATUS Status;

    /* First of all, so that no failure below leaves the chip open */
    FdoExtension->WriteFence = TRUE;
    FdoExtension->WriteRangeCount = 0;

    if (FdoExtension->RegisterLength < QCOM_REGISTERS_END)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Status = FdtDriverOpen(FdoExtension->PhysicalDevice, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;

    Extension = ExAllocatePoolZero(NonPagedPool, sizeof(*Extension), TAG_SDBUS);
    if (!Extension)
    {
        FdtDriverClose(&Tree);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Extension->Header.Ops = &SdBusQcomOps;
    Extension->Source = GCC_SOURCE_PLL6_BY_2;
    Extension->StrobeDelay = QCOM_STROBE_DELAY_DEFAULT;

    Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    Clocks = FdtGetProperty(&Tree.Fdt, Tree.Node, "clocks", &Length);
    if (Clocks && FdtReadCells(Clocks, Length, 0, 1, &Phandle))
    {
        Node = FdtDriverFindPhandle(&Tree, (ULONG)Phandle);
        if (Node != FDT_NO_NODE)
            Extension->Gcc = FdtDriverMapReg(&Tree, Node, 0, NULL, &Extension->GccSize);
    }
    if (Extension->Gcc && Extension->GccSize >= GCC_LAST_REGISTER + sizeof(ULONG))
        Status = SdBusQcomStartClocks(Extension->Gcc);
    if (NT_SUCCESS(Status))
        Status = FdtDriverPassStreams(&Tree, Tree.Node);
    if (NT_SUCCESS(Status))
    {
        SdBusQcomReadWriteRanges(&Tree, FdoExtension);
        SdBusQcomAllowFastModes(&Tree, FdoExtension, Extension);
    }
    FdtDriverClose(&Tree);
    if (!NT_SUCCESS(Status))
    {
        if (Extension->Gcc)
            MmUnmapIoSpace(Extension->Gcc, Extension->GccSize);
        ExFreePoolWithTag(Extension, TAG_SDBUS);
        return Status;
    }

    FdoExtension->HardwareExtension = &Extension->Header;
    FdoExtension->Adma2ViaAdapter = TRUE;
    FdoExtension->Adma2Allow64 = TRUE;
    /* Every read of the port gives the first word of the block again */
    FdoExtension->NoDataPort = TRUE;
    /* The delay line that samples in HS400 only runs at full speed */
    FdoExtension->Hs400NeedsFullClock = TRUE;
    SdBusProtectedRegister(FdoExtension);
    return STATUS_SUCCESS;
}
