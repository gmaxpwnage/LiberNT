/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Snapdragon 670 eMMC host never clocks the card too fast on its way through HS200 and HS400, and finds the sampling point
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#include <hostrt.h>

static ULONG Model(volatile VOID *Address, ULONG Size, BOOLEAN Write, ULONG Value);
#undef READ_REGISTER_UCHAR
#undef READ_REGISTER_USHORT
#undef READ_REGISTER_ULONG
#undef WRITE_REGISTER_UCHAR
#undef WRITE_REGISTER_USHORT
#undef WRITE_REGISTER_ULONG
#define READ_REGISTER_UCHAR(Address) ((UCHAR)Model(Address, 1, FALSE, 0))
#define READ_REGISTER_USHORT(Address) ((USHORT)Model(Address, 2, FALSE, 0))
#define READ_REGISTER_ULONG(Address) Model(Address, 4, FALSE, 0)
#define WRITE_REGISTER_UCHAR(Address, Value) ((VOID)Model(Address, 1, TRUE, Value))
#define WRITE_REGISTER_USHORT(Address, Value) ((VOID)Model(Address, 2, TRUE, Value))
#define WRITE_REGISTER_ULONG(Address, Value) ((VOID)Model(Address, 4, TRUE, Value))

#include <libernt/drivers/fdtdrv.h>
#define FdtGetProperty TestGetProperty
#define FdtReadCells TestReadCells
static const VOID *TestGetProperty(const FDT *Tree, ULONG Node, PCSTR Name, PULONG Length);
static BOOLEAN TestReadCells(const VOID *Data, ULONG Length, ULONG Cell, ULONG Count, PULONG64 Value);
#include "drivers/bus/sd/qcom.c"
#include "drivers/bus/sd/sdhost.h"
#include "drivers/bus/sd/dwmmc.h"

static ULONG Host[0x1000 / 4], Gcc[0x90000 / 4], Requests[0x10000 / 4];
static ULONG Version, GoodPhases, TuningBlocks, CardKhz, FastestKhz, Votes, StrobeLocks;
static BOOLEAN NoSupply, NoLock, HasHs400, Unfenced;
static FDO_EXTENSION Fdo;

static ULONG GeneratorKhz(VOID)
{
    switch (Gcc[(GCC_SDCC1_SOURCE + 4) / 4] & GCC_SOURCE_CONFIG_MASK)
    {
        case GCC_SOURCE_CRYSTAL: return 19200;
        case GCC_SOURCE_PLL6: return 384000;
        case GCC_SOURCE_PLL6_BY_2: return 192000;
    }
    HostFail("unknown source of the card clock");
    return 0;
}

static VOID CardClock(VOID)
{
    USHORT Control = ((PUSHORT)Host)[SDHCI_CLOCK_CONTROL / 2];
    ULONG Divisor = (Control >> 8) | ((Control & 0xc0) << 2);

    CardKhz = 0;
    if (!(Control & SDHCI_CLK_SD_CLK_ENABLE))
        return;
    CardKhz = GeneratorKhz() / (Divisor ? 2 * Divisor : 1);
    if ((Host[QCOM_VENDOR / 4] & QCOM_VENDOR_CLOCK_MASK) == QCOM_VENDOR_CLOCK_BY_2)
        CardKhz /= 2;
    FastestKhz = max(FastestKhz, CardKhz);
}

static ULONG Model(volatile VOID *Address, ULONG Size, BOOLEAN Write, ULONG Value)
{
    PUCHAR Byte = (PUCHAR)Address;
    ULONG Offset, Result = 0;

    if (Byte >= (PUCHAR)Host && Byte + Size <= (PUCHAR)Host + sizeof(Host))
    {
        Offset = Byte - (PUCHAR)Host;
        if (Write)
        {
            RtlCopyMemory(Byte, &Value, Size);
            if (Offset == QCOM_POWER_CLEAR)
                Host[QCOM_POWER_STATUS / 4] &= ~Value;
            if (Offset == SDHCI_HOST_CONTROL2 && (Value & SDHCI_HC2_V18_SIGNAL_ENABLE))
                Host[QCOM_POWER_STATUS / 4] |= 4;
            if (Offset == SDHCI_CLOCK_CONTROL && (Value & SDHCI_CLK_INT_CLK_ENABLE))
                *(PUSHORT)Byte |= SDHCI_CLK_INT_CLK_STABLE;
            CardClock();
            return 0;
        }
        if (Offset == QCOM_VERSION)
            return Version;
        if (Offset == QCOM_DLL_STATUS)
        {
            ULONG Config = Host[QCOM_DLL_CONFIG / 4];

            if (!NoLock && (Config & QCOM_DLL_ENABLE) && !(Config & (QCOM_DLL_RESET | QCOM_DLL_POWER_DOWN)) &&
                !(Host[QCOM_DLL_CONFIG2 / 4] & QCOM_DLL_CLOCK_OFF))
            {
                Result = QCOM_DLL_LOCKED;
                if (Host[QCOM_DLL_CONFIG2 / 4] & QCOM_DLL_STROBE_CALIBRATE)
                {
                    StrobeLocks++;
                    HOST_CHECK(Host[QCOM_STROBE_DELAY / 4] == 0xc3040873);
                    HOST_CHECK(CardKhz == 192000);
                    Result |= QCOM_DLL_STROBE_LOCKED;
                }
            }
            return Result;
        }
        RtlCopyMemory(&Result, Byte, Size);
        return Result;
    }
    HOST_CHECK(Size == 4);
    if (Byte >= (PUCHAR)Gcc && Byte < (PUCHAR)Gcc + sizeof(Gcc))
    {
        Offset = Byte - (PUCHAR)Gcc;
        if (!Write)
            return Gcc[Offset / 4];
        if (Offset == GCC_SDCC1_SOURCE || Offset == GCC_SDCC1_CRYPTO_SOURCE)
            Value &= ~GCC_SOURCE_UPDATE;
        /* Only with the supplies at their normal level */
        if (Offset == GCC_SDCC1_SOURCE + 4 && (Value & GCC_SOURCE_CONFIG_MASK) == GCC_SOURCE_PLL6)
            HOST_CHECK(Votes == 2);
        Gcc[Offset / 4] = Value;
        CardClock();
        return 0;
    }
    if (Byte >= (PUCHAR)Requests && Byte < (PUCHAR)Requests + sizeof(Requests))
    {
        Offset = Byte - (PUCHAR)Requests;
        if (!Write)
            return Offset == 0xd00 + 672 + 0x3c ? (NoSupply ? 0 : 0x10000) : Requests[Offset / 4];
        Requests[Offset / 4] = Value;
        if (Offset == 0xd00 + 672 + 0x38)
        {
            ULONG Supply = Requests[(0xd00 + 672 + 0x34) / 4];

            /* The memory supply goes up first */
            HOST_CHECK(Votes == 0 ? Supply == QCOM_SUPPLY_MX && Value == 3 : Supply == QCOM_SUPPLY_CX && Value == 6);
            Votes++;
        }
        return 0;
    }
    HostFail("register access outside the blocks");
    return 0;
}

/* The lock around power requests */
static KEVENT PowerLock;
static LONG LockOpen;
PKEVENT NTAPI IoCreateSynchronizationEvent(PUNICODE_STRING Name, PHANDLE Handle)
{
    if (!LockOpen++)
        KeInitializeEvent(&PowerLock, SynchronizationEvent, TRUE);
    *Handle = &PowerLock;
    return &PowerLock;
}
NTSTATUS NTAPI ZwClose(HANDLE Handle) { HOST_CHECK(Handle == &PowerLock); LockOpen--; return STATUS_SUCCESS; }

static LONG Mapped;
VOID NTAPI MmUnmapIoSpace(PVOID Address, SIZE_T Size)
{
    HOST_CHECK((Address == (PVOID)Gcc && Size == sizeof(Gcc)) || (Address == (PVOID)Requests && Size == sizeof(Requests)));
    Mapped--;
}

/* The device tree */
NTSTATUS NTAPI FdtDriverOpen(PDEVICE_OBJECT Device, PFDT_DRIVER_TREE Tree) { RtlZeroMemory(Tree, sizeof(*Tree)); Tree->Node = 1; return STATUS_SUCCESS; }
VOID NTAPI FdtDriverClose(PFDT_DRIVER_TREE Tree) { Tree->Node = 0; }
ULONG NTAPI FdtDriverFindPhandle(PFDT_DRIVER_TREE Tree, ULONG Phandle) { return Phandle; }
ULONG NTAPI FdtDriverFindParentNode(PFDT_DRIVER_TREE Tree, ULONG Node) { HOST_CHECK(Node == 3); return 4; }
NTSTATUS NTAPI FdtDriverPassStreams(PFDT_DRIVER_TREE Tree, ULONG Node) { return STATUS_SUCCESS; }

PUCHAR NTAPI FdtDriverMapReg(PFDT_DRIVER_TREE Tree, ULONG Node, ULONG Index, PULONG64 Address, PULONG Size)
{
    HOST_CHECK((Node == 2 && Index == 0) || (Node == 4 && Index == 2));
    Mapped++;
    *Size = Node == 2 ? sizeof(Gcc) : sizeof(Requests);
    return Node == 2 ? (PUCHAR)Gcc : (PUCHAR)Requests;
}

static const VOID *TestGetProperty(const FDT *Tree, ULONG Node, PCSTR Name, PULONG Length)
{
    static const UCHAR Clock[] = { 0, 0, 0, 2 }, Domain[] = { 0, 0, 0, 3 }, Delay[] = { 0xc3, 4, 8, 0x73 };

    *Length = 4;
    if (!strcmp(Name, "clocks")) return Clock;
    if (!strcmp(Name, "power-domains")) return Domain;
    if (!strcmp(Name, "qcom,ddr-config")) return Delay;
    *Length = 0;
    if (!strcmp(Name, "mmc-hs200-1_8v") || (!strcmp(Name, "mmc-hs400-1_8v") && HasHs400)) return Clock;
    return NULL;
}

static BOOLEAN TestReadCells(const VOID *Data, ULONG Length, ULONG Cell, ULONG Count, PULONG64 Value)
{
    const UCHAR *b = (const UCHAR *)Data + Cell * 4;

    HOST_CHECK(Count == 1);
    if ((Cell + 1) * 4 > Length)
        return FALSE;
    *Value = (ULONG)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3];
    return TRUE;
}

VOID SdBusProtectedRegister(PFDO_EXTENSION FdoExtension) { }
NTSTATUS SdHostSetClock(PFDO_EXTENSION FdoExtension, ULONG TargetClockKhz) { return STATUS_NOT_SUPPORTED; }
NTSTATUS DwMmcSetClock(PFDO_EXTENSION FdoExtension, ULONG TargetClockKhz) { return STATUS_NOT_SUPPORTED; }
VOID SdBusHardwareSetPllClock(PFDO_EXTENSION FdoExtension, ULONG TargetClockKhz) { }
VOID SdBusHardwarePrepareClock(PFDO_EXTENSION FdoExtension, ULONG TargetClockKhz) { SdBusQcomOps.PrepareClock(FdoExtension, TargetClockKhz); }
#include <sdbus_qcom_code.h>

NTSTATUS SdBusReadTuningBlock(PFDO_EXTENSION FdoExtension)
{
    static const UCHAR Phases[] = { 0, 1, 3, 2, 7, 6, 4, 5, 15, 14, 12, 13, 8, 9, 11, 10 };
    ULONG Phase = Phases[(Host[QCOM_DLL_CONFIG / 4] & QCOM_DLL_PHASE_MASK) >> QCOM_DLL_PHASE_SHIFT];

    HOST_CHECK(CardKhz == 192000);
    HOST_CHECK(Host[QCOM_DLL_CONFIG / 4] & QCOM_DLL_OUTPUT);
    TuningBlocks++;
    return GoodPhases & (1UL << Phase) ? STATUS_SUCCESS : STATUS_SD_DATA_CRC_ERROR;
}

static ULONG CurrentPhase(VOID)
{
    ULONG Code = (Host[QCOM_DLL_CONFIG / 4] & QCOM_DLL_PHASE_MASK) >> QCOM_DLL_PHASE_SHIFT, Phase;

    for (Phase = 0; (Phase ^ (Phase >> 1)) != Code; Phase++) ;
    return Phase;
}

static VOID Start(VOID)
{
    ULONG Caps = 0x762dc8b2, Caps2 = 0x0200808f;

    RtlZeroMemory(Host, sizeof(Host));
    RtlZeroMemory(Gcc, sizeof(Gcc));
    Gcc[GCC_PLL0_MODE / 4] = Gcc[GCC_PLL6_MODE / 4] = GCC_PLL_LOCKED;
    Host[QCOM_DLL_CONFIG2 / 4] = 0x0020a000;
    Votes = FastestKhz = TuningBlocks = StrobeLocks = 0;
    RtlZeroMemory(&Fdo, sizeof(Fdo));
    Fdo.HostType = SdBusHostSdhci;
    Fdo.RegisterBase = (PVOID)Host;
    Fdo.RegisterLength = sizeof(Host);
    HOST_CHECK(SdBusQcomAttach(&Fdo) == STATUS_SUCCESS);
    HOST_CHECK(Fdo.WriteFence && Fdo.WriteRangeCount == 0);
    SdBusQcomOps.GetSlotCapabilities(&Fdo, &Caps, &Caps2);
    Fdo.HostCapabilities = Caps;
    Fdo.HostCapabilities2 = Caps2;
    Fdo.MaxClockFrequency = SdBusQcomOps.GetBaseClock(&Fdo);
    SdBusQcomOps.InitializeController(&Fdo);
    HOST_CHECK(SdBusProgramClock(&Fdo, 400) == STATUS_SUCCESS);
    HOST_CHECK(CardKhz == 400);
}

static VOID TestPhases(VOID)
{
    static const struct { ULONG Good, Phase; } Cases[] =
    {
        { 0x0001, 0 }, { 0x8000, 15 }, { 0x00f0, 6 }, { 0x0ff0, 9 }, { 0xf00f, 1 }, { 0xff01, 13 }, { 0xffff, 11 }, { 0x0f3f, 3 }, { 0xfffe, 11 },
    };
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Cases); i++)
        HOST_CHECK(SdBusQcomChoosePhase(Cases[i].Good) == Cases[i].Phase);
    for (i = 1; i < 0x10000; i++)
        HOST_CHECK(i & (1UL << SdBusQcomChoosePhase(i)));
}

int main(void)
{
    TestPhases();

    /* HS400 with strobe, an error, back to High Speed, and once more after a reset of the host in the middle of HS400 */
    Version = 0x1000006c;
    HasHs400 = TRUE;
    Start();
    HOST_CHECK(Votes == 2);
    HOST_CHECK(Gcc[(GCC_SDCC1_CRYPTO_SOURCE + 4) / 4] == GCC_SOURCE_PLL0_BY_2);
    HOST_CHECK((Fdo.HostCapabilities2 & 7) == SDHCI_CAP2_SDR104_SUPPORT && (Fdo.HostCapabilities & SDHCI_CAP_VOLTAGE_180));
    HOST_CHECK(SdBusQcomOps.SetHs400EnhancedStrobe(&Fdo, FALSE) == STATUS_SUCCESS);
    HOST_CHECK(SdBusQcomOps.SetHs400EnhancedStrobe(&Fdo, TRUE) == STATUS_SUCCESS);
    HOST_CHECK(StrobeLocks == 0 && Host[QCOM_POWER_STATUS / 4] == 0);
    HOST_CHECK(SdBusProgramClock(&Fdo, MMC_HS400_KHZ) == STATUS_SUCCESS);
    HOST_CHECK(CardKhz == 192000 && GeneratorKhz() == 384000);
    HOST_CHECK(SdBusQcomOps.SetHs400EnhancedStrobe(&Fdo, TRUE) == STATUS_SUCCESS);
    HOST_CHECK(StrobeLocks == 1 && (Host[QCOM_STROBE / 4] & QCOM_STROBE_FOR_COMMANDS));
    SdBusQcomOps.RestoreTiming(&Fdo);
    HOST_CHECK(StrobeLocks == 2 && TuningBlocks == 0);
    HOST_CHECK(SdBusProgramClock(&Fdo, MMC_HIGH_SPEED_KHZ) == STATUS_SUCCESS);
    HOST_CHECK(GeneratorKhz() == 192000);
    HOST_CHECK(SdBusQcomOps.SetHs400EnhancedStrobe(&Fdo, FALSE) == STATUS_SUCCESS);
    HOST_CHECK(CardKhz == 48000 && (Host[QCOM_DLL_CONFIG / 4] & QCOM_DLL_POWER_DOWN));
    SdBusQcomOps.RestoreTiming(&Fdo);
    HOST_CHECK(StrobeLocks == 2 && TuningBlocks == 0);
    HOST_CHECK(SdBusQcomOps.SetHs400EnhancedStrobe(&Fdo, TRUE) == STATUS_SUCCESS);
    HOST_CHECK(SdBusProgramClock(&Fdo, MMC_HS400_KHZ) == STATUS_SUCCESS);
    ((PUSHORT)Host)[SDHCI_CLOCK_CONTROL / 2] = 0;
    SdBusQcomOps.InitializeController(&Fdo);
    HOST_CHECK(GeneratorKhz() == 192000 && !(Host[QCOM_VENDOR / 4] & QCOM_VENDOR_MODE_MASK));
    HOST_CHECK(SdBusProgramClock(&Fdo, 400) == STATUS_SUCCESS && CardKhz == 400);
    HOST_CHECK(FastestKhz == 192000);

    /* Straight out of HS400 at full speed */
    HOST_CHECK(SdBusQcomOps.SetHs400EnhancedStrobe(&Fdo, TRUE) == STATUS_SUCCESS);
    HOST_CHECK(SdBusProgramClock(&Fdo, MMC_HS400_KHZ) == STATUS_SUCCESS);
    HOST_CHECK(SdBusQcomOps.SetHs400EnhancedStrobe(&Fdo, FALSE) == STATUS_SUCCESS);
    HOST_CHECK(FastestKhz == 192000);
    SdBusQcomRelease(&Fdo);

    /* HS200 */
    HasHs400 = FALSE;
    Start();
    HOST_CHECK(SdBusQcomOps.SetHs400EnhancedStrobe(&Fdo, FALSE) == STATUS_NOT_SUPPORTED);
    HOST_CHECK(SdBusProgramClock(&Fdo, MMC_HS200_KHZ) == STATUS_SUCCESS);
    HOST_CHECK((((PUSHORT)Host)[SDHCI_HOST_CONTROL2 / 2] & SDHCI_HC2_UHS_MODE_MASK) == SDHCI_HC2_UHS_SDR104);
    GoodPhases = 0x0ff0;
    HOST_CHECK(SdBusQcomOps.Tune(&Fdo) == STATUS_SUCCESS);
    HOST_CHECK(TuningBlocks == 16 && CurrentPhase() == 9);
    GoodPhases = 0xf00f;
    SdBusQcomOps.RestoreTiming(&Fdo);
    HOST_CHECK(TuningBlocks == 32 && CurrentPhase() == 1);
    GoodPhases = 0xffff;
    HOST_CHECK(SdBusQcomOps.Tune(&Fdo) == STATUS_SUCCESS);
    HOST_CHECK(TuningBlocks == 32 + 16 * QCOM_TUNING_ROUNDS && CurrentPhase() == 11);
    GoodPhases = 0;
    HOST_CHECK(SdBusQcomOps.Tune(&Fdo) == STATUS_SD_TUNING_FAILED);
    NoLock = TRUE;
    HOST_CHECK(SdBusQcomOps.Tune(&Fdo) == STATUS_IO_TIMEOUT);
    NoLock = FALSE;
    HOST_CHECK(FastestKhz == 192000 && Votes == 2);
    SdBusQcomRelease(&Fdo);

    /* Without the supplies, or on another version of the host, only High Speed is left */
    HasHs400 = TRUE;
    NoSupply = TRUE;
    Start();
    HOST_CHECK(!(Fdo.HostCapabilities2 & SDHCI_CAP2_SDR104_SUPPORT));
    HOST_CHECK(SdBusQcomOps.SetHs400EnhancedStrobe(&Fdo, TRUE) == STATUS_NOT_SUPPORTED);
    SdBusQcomRelease(&Fdo);
    NoSupply = FALSE;
    Version = 0x10000071;
    Start();
    HOST_CHECK(Votes == 0 && !(Fdo.HostCapabilities2 & SDHCI_CAP2_SDR104_SUPPORT));
    SdBusQcomRelease(&Fdo);
    HOST_CHECK(!Mapped && !LockOpen);
    return HOST_CHECK_DONE();
}
