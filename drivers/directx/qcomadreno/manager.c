/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Power, clocks and the graphics management processor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "adreno.h"

#define ADR_MANAGER_FIRMWARE        L"\\SystemRoot\\system32\\drivers\\qcom\\a630_gmu.bin"
#define ADR_MANAGER_CODE_SIZE       0x8000
#define ADR_MANAGER_STARTED         0xbabeface
#define ADR_POLL_MS                 200
/* Shorter than one tick of the system timer. Most answers come long before */
#define ADR_SPIN_US                 2000
#define ADR_SPIN_STEP_US            10

/* SDM670 global clock controller */
#define ADR_GCC_AXI                 0x44038
#define ADR_GCC_PLL_GATES           0x52004
#define ADR_GCC_PLL_GPU             0x18000
#define ADR_GCC_CONFIG_BUS          0x71004
#define ADR_GCC_MEMORY_NETWORK      0x7100c
#define ADR_GCC_SNOOP               0x71018
#define ADR_GCC_ENABLE              1

/* Graphics clock controller */
#define ADR_GPUCC_GX_DOMAIN         0x100c
#define ADR_GPUCC_CX_DOMAIN         0x106c
#define ADR_GPUCC_GMU_CLOCK         0x1098
#define ADR_GPUCC_CRYSTAL_CLOCK     0x109c
#define ADR_GPUCC_GMU_UPDATE        0x1120
#define ADR_GPUCC_GMU_SOURCE        0x1124
#define ADR_GPUCC_CX_STATUS         0x1540
#define ADR_GPUCC_DOMAIN_SOFTWARE   0x7
#define ADR_GPUCC_DOMAIN_OFF        0x1
#define ADR_GPUCC_DOMAIN_ON         0x80000000UL
#define ADR_GPUCC_DOMAIN_RETAIN     0x800
#define ADR_GPUCC_GMU_200MHZ        0x602
#define ADR_GPUCC_GMU_CLOCK_ON      0xff1

/* Management registers, in dwords from the start of the graphics block */
#define ADR_GMU_SPTPRAC_POWER       0x1a881
#define ADR_GMU_ITCM                0x1b400
#define ADR_GMU_BOOT_SLUMBER_OPTION 0x1cbf8
#define ADR_GMU_GX_VOTE_IDX         0x1cbf9
#define ADR_GMU_MX_VOTE_IDX         0x1cbfa
#define ADR_GMU_DCVS_ACK_OPTION     0x1cbfc
#define ADR_GMU_DCVS_PERF_SETTING   0x1cbfd
#define ADR_GMU_DCVS_BW_SETTING     0x1cbfe
#define ADR_GMU_DCVS_RETURN         0x1cbff
#define ADR_GMU_ICACHE_CONFIG       0x1f400
#define ADR_GMU_DCACHE_CONFIG       0x1f401
#define ADR_GMU_SYS_BUS_CONFIG      0x1f40f
#define ADR_GMU_CM3_SYSRESET        0x1f800
#define ADR_GMU_CM3_BOOT_CONFIG     0x1f801
#define ADR_GMU_CM3_FW_INIT_RESULT  0x1f81c
#define ADR_GMU_CM3_CFG             0x1f82d
#define ADR_GMU_TIME                0x1f888
#define ADR_GMU_INTER_FRAME_CTRL    0x1f8c0
#define ADR_GMU_SPTPRAC_STATUS      0x1f8d0
#define ADR_GMU_RPMH_CTRL           0x1f8e8
#define ADR_GMU_POWER_STATE         0x1f8ec
#define ADR_GMU_CP_MSG              0x1f900
#define ADR_GMU_CP_RESP             0x1f901
#define ADR_GMU_HFI_CTRL_STATUS     0x1f980
#define ADR_GMU_HFI_SFR_ADDR        0x1f982
#define ADR_GMU_HFI_QTBL_INFO       0x1f984
#define ADR_GMU_HFI_QTBL_ADDR       0x1f985
#define ADR_GMU_HFI_CTRL_INIT       0x1f986
#define ADR_GMU_TO_HOST_CLEAR       0x1f991
#define ADR_GMU_TO_HOST_STATUS      0x1f992
#define ADR_GMU_FROM_HOST_SET       0x1f994
#define ADR_GMU_GENERAL_7           0x1f9cc
#define ADR_GMU_SEQUENCER_REQUEST   0x23b07
#define ADR_GMU_SEQUENCER_ANSWER    0x23b08
#define ADR_GMU_RSCC                0x23400
#define ADR_GMU_RSCC_STATUS         (ADR_GMU_RSCC + 0x4)
#define ADR_GMU_RSCC_BUSY           (ADR_GMU_RSCC + 0x101)
#define ADR_GMU_AHB_FENCE_CTRL      0x23b10
#define ADR_GMU_AHB_FENCE_RANGE_0   0x23b11

#define ADR_SPTPRAC_ON              0x778000
#define ADR_SPTPRAC_OFF             0x778001
#define ADR_SPTPRAC_STATUS_OFF      0x4
#define ADR_SPTPRAC_STATUS_MASK     0x38
#define ADR_SPTPRAC_STATUS_ON       0x28
#define ADR_POWER_STATE_SLUMBER     0xf
#define ADR_SEQUENCER_SLEEP         1
#define ADR_SEQUENCER_WAKE          2
#define ADR_RSCC_STATUS_ASLEEP      0x10000
#define ADR_GMU_CHIP_ID             0x06015100

/* Doorbell pairs: the bit that asks and the bit that answers */
#define ADR_MESSAGE_BIT             0
#define ADR_REQUEST_AWAKE           16
#define ADR_ANSWER_AWAKE            24
#define ADR_REQUEST_SLUMBER         22
#define ADR_ANSWER_SLUMBER          30
#define ADR_REQUEST_LEVEL           23
#define ADR_ANSWER_LEVEL            31

typedef struct _ADR_VALUE
{
    ULONG Offset;
    ULONG Value;
} ADR_VALUE;

static
ULONG
AdrGmuRead(
    _In_ PADR_ADAPTER Adapter,
    _In_ ULONG Register)
{
    return AdrRead(&Adapter->Gmu, Register * sizeof(ULONG) - (ULONG)(Adapter->GmuBase - Adapter->GpuBase));
}

static
VOID
AdrGmuWrite(
    _In_ PADR_ADAPTER Adapter,
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    AdrWrite(&Adapter->Gmu, Register * sizeof(ULONG) - (ULONG)(Adapter->GmuBase - Adapter->GpuBase), Value);
}

static
VOID
AdrSetBits(
    _In_ const ADR_WINDOW *Window,
    _In_ ULONG Offset,
    _In_ ULONG Bits)
{
    AdrWrite(Window, Offset, AdrRead(Window, Offset) | Bits);
}

static
NTSTATUS
AdrGmuPoll(
    _In_ PADR_ADAPTER Adapter,
    _In_ ULONG Register,
    _In_ ULONG Mask,
    _In_ ULONG Expected,
    _In_z_ PCSTR What)
{
    ULONG Waited, Value = 0;

    for (Waited = 0; Waited < ADR_SPIN_US / ADR_SPIN_STEP_US + ADR_POLL_MS; ++Waited)
    {
        Value = AdrGmuRead(Adapter, Register);
        if ((Value & Mask) == Expected)
            return STATUS_SUCCESS;
        if (Waited < ADR_SPIN_US / ADR_SPIN_STEP_US)
            KeStallExecutionProcessor(ADR_SPIN_STEP_US);
        else
            AdrSleep(1);
    }
    DPRINT1("qcomadreno: %s timed out, register %05lx reads %08lx\n", What, Register, Value);
    return STATUS_IO_TIMEOUT;
}

static
NTSTATUS
AdrGmuRequest(
    _In_ PADR_ADAPTER Adapter,
    _In_ ULONG Request,
    _In_ ULONG Answer,
    _In_ BOOLEAN Hold,
    _In_z_ PCSTR What)
{
    NTSTATUS Status;

    AdrGmuWrite(Adapter, ADR_GMU_FROM_HOST_SET, 1UL << Request);
    Status = AdrGmuPoll(Adapter, ADR_GMU_TO_HOST_STATUS, 1UL << Answer, 1UL << Answer, What);
    AdrGmuWrite(Adapter, ADR_GMU_TO_HOST_CLEAR, 1UL << Answer);
    if (!Hold)
        AdrGmuWrite(Adapter, ADR_GMU_FROM_HOST_SET, 1UL << Answer);
    return Status;
}

static
NTSTATUS
AdrDomainOff(
    _In_ PADR_ADAPTER Adapter,
    _In_ ULONG Domain,
    _In_ ULONG StatusRegister)
{
    ULONG Waited, Value = AdrRead(&Adapter->ClockController, Domain) & ~ADR_GPUCC_DOMAIN_SOFTWARE;

    AdrWrite(&Adapter->ClockController, Domain, Value | ADR_GPUCC_DOMAIN_OFF);
    for (Waited = 0; AdrRead(&Adapter->ClockController, StatusRegister) & ADR_GPUCC_DOMAIN_ON; ++Waited)
    {
        if (Waited == ADR_POLL_MS)
        {
            DPRINT1("qcomadreno: power domain %04lx did not turn off\n", Domain);
            return STATUS_IO_TIMEOUT;
        }
        AdrSleep(1);
    }
    return STATUS_SUCCESS;
}

NTSTATUS
AdrPowerOn(
    _Inout_ PADR_ADAPTER Adapter)
{
    ULONG Waited;

    AdrSetBits(&Adapter->GlobalClocks, ADR_GCC_CONFIG_BUS, ADR_GCC_ENABLE);
    AdrSetBits(&Adapter->GlobalClocks, ADR_GCC_PLL_GATES, ADR_GCC_PLL_GPU);
    AdrSetBits(&Adapter->GlobalClocks, ADR_GCC_AXI, ADR_GCC_ENABLE);
    AdrSetBits(&Adapter->GlobalClocks, ADR_GCC_MEMORY_NETWORK, ADR_GCC_ENABLE);
    AdrSetBits(&Adapter->GlobalClocks, ADR_GCC_SNOOP, ADR_GCC_ENABLE);

    AdrWrite(&Adapter->ClockController, ADR_GPUCC_CX_DOMAIN,
             AdrRead(&Adapter->ClockController, ADR_GPUCC_CX_DOMAIN) & ~ADR_GPUCC_DOMAIN_SOFTWARE);
    for (Waited = 0; !(AdrRead(&Adapter->ClockController, ADR_GPUCC_CX_STATUS) & ADR_GPUCC_DOMAIN_ON); ++Waited)
    {
        if (Waited == ADR_POLL_MS)
        {
            DPRINT1("qcomadreno: the power domain did not turn on\n");
            return STATUS_IO_TIMEOUT;
        }
        AdrSleep(1);
    }

    AdrSetBits(&Adapter->ClockController, ADR_GPUCC_CRYSTAL_CLOCK, 1);
    AdrWrite(&Adapter->ClockController, ADR_GPUCC_GMU_SOURCE, ADR_GPUCC_GMU_200MHZ);
    AdrWrite(&Adapter->ClockController, ADR_GPUCC_GMU_UPDATE, 1);
    for (Waited = 0; AdrRead(&Adapter->ClockController, ADR_GPUCC_GMU_UPDATE) & 1; ++Waited)
    {
        if (Waited == ADR_POLL_MS)
        {
            DPRINT1("qcomadreno: the management clock did not switch\n");
            return STATUS_IO_TIMEOUT;
        }
        AdrSleep(1);
    }
    AdrSetBits(&Adapter->ClockController, ADR_GPUCC_GMU_CLOCK, ADR_GPUCC_GMU_CLOCK_ON);
    AdrSleep(1);
    return STATUS_SUCCESS;
}

/* What the always-on power sequencers run when the graphics block sleeps and wakes */
static
VOID
AdrWritePowerSequences(
    _Inout_ PADR_ADAPTER Adapter)
{
    static const ADR_VALUE Resource[] =
    {
        { 0x010, 0x01000000 }, { 0x02c, 1 }, { 0x038, 0 }, { 0x034, 0 }, { 0x040, 0 }, { 0x03c, 0 },
        { 0x048, 0x80000000 }, { 0x044, 0 }, { 0x400, 0 }, { 0x020, 0x4520 }, { 0x024, 0x4510 }, { 0x028, 0x4514 },
        { 0x600, 0xa7a506a0 }, { 0x604, 0xa1e6a6e7 }, { 0x608, 0xa2e081e1 }, { 0x60c, 0xe9a982e2 },
        { 0x610, 0x0020e8a8 },
    };
    static const ULONG Sequence[] = { 0xfebea1e1, 0xa5a4a3a2, 0x8382a6e0, 0xbce3e284, 0x002081fc };
    static const ADR_VALUE Controller[] =
    {
        { 0x55cc, 7 }, { 0x55d0, 0 }, { 0x55c8, 0 },
        { 0x55d4, 0x10108 }, { 0x55d8, 0x30010 }, { 0x55dc, 1 },
        { 0x55e4, 0x10108 }, { 0x55e8, 0x30000 }, { 0x55ec, 0 },
        { 0x55f4, 0x10108 }, { 0x55f8, 0x30080 }, { 0x55fc, 0 },
        { 0x575c, 7 }, { 0x5760, 0 }, { 0x5758, 0 },
        { 0x5764, 0x10108 }, { 0x5768, 0x30010 }, { 0x576c, 2 },
        { 0x5774, 0x10108 }, { 0x5778, 0x30000 }, { 0x577c, 3 },
        { 0x5784, 0x10108 }, { 0x5788, 0x30080 }, { 0x578c, 3 },
        { 0x4520, 0 }, { 0x4500, 0x80000001 },
    };
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Resource); ++Index)
        AdrGmuWrite(Adapter, ADR_GMU_RSCC + Resource[Index].Offset / sizeof(ULONG), Resource[Index].Value);
    for (Index = 0; Index < RTL_NUMBER_OF(Sequence); ++Index)
        AdrWrite(&Adapter->PowerSequence, Index * sizeof(ULONG), Sequence[Index]);
    for (Index = 0; Index < RTL_NUMBER_OF(Controller); ++Index)
        AdrWrite(&Adapter->PowerController, Controller[Index].Offset, Controller[Index].Value);
    __dsb(_ARM64_BARRIER_SY);
}

static
NTSTATUS
AdrLoadManager(
    _Inout_ PADR_ADAPTER Adapter)
{
    PULONG Code;
    ULONG Size, Index;
    NTSTATUS Status;

    Status = AdrReadFile(ADR_MANAGER_FIRMWARE, (PVOID *)&Code, &Size);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomadreno: %ws could not be read: %lx\n", ADR_MANAGER_FIRMWARE, Status);
        return Status;
    }
    if (Size > ADR_MANAGER_CODE_SIZE || (Size & (sizeof(ULONG) - 1)))
        Status = STATUS_INVALID_IMAGE_FORMAT;
    for (Index = 0; NT_SUCCESS(Status) && Index < Size / sizeof(ULONG); ++Index)
        AdrGmuWrite(Adapter, ADR_GMU_ITCM + Index, Code[Index]);
    ExFreePoolWithTag(Code, ADR_TAG);
    return Status;
}

static
NTSTATUS
AdrExchangeMessages(
    _Inout_ PADR_ADAPTER Adapter)
{
    volatile ULONG *Table = (volatile ULONG *)(Adapter->Kernel + ADR_HFI_OFFSET);
    volatile ULONG *Commands = Table + ADR_HFI_QUEUE_SIZE / sizeof(ULONG);
    volatile ULONG *Answers = Commands + ADR_HFI_QUEUE_SIZE / sizeof(ULONG);
    volatile ULONG *CommandHeader = Table + ADR_HFI_HEADER_DWORDS;
    volatile ULONG *AnswerHeader = CommandHeader + ADR_HFI_QUEUE_DWORDS;
    PULONG Message;
    ULONG Index, Dword, Count, Position = 0, Read = 0, Error;
    NTSTATUS Status = STATUS_SUCCESS;

    Message = ExAllocatePoolWithTag(PagedPool, ADR_HFI_MAX_DWORDS * sizeof(ULONG), ADR_TAG);
    if (!Message)
        return STATUS_INSUFFICIENT_RESOURCES;
    for (Index = 0; Index < ADR_HFI_MESSAGES; ++Index)
    {
        Count = AdrHfiBuildMessage(Index, Message);
        for (Dword = 0; Dword < Count; ++Dword)
            Commands[Position + Dword] = Message[Dword];
        Position += Count;
        __dsb(_ARM64_BARRIER_SY);
        CommandHeader[ADR_HFI_WRITE_INDEX] = Position;
        __dsb(_ARM64_BARRIER_SY);
        Status = AdrGmuRequest(Adapter, ADR_MESSAGE_BIT, ADR_MESSAGE_BIT, TRUE, "a management message");
        if (!NT_SUCCESS(Status))
            break;
        if (AnswerHeader[ADR_HFI_WRITE_INDEX] == Read)
        {
            Status = STATUS_DEVICE_PROTOCOL_ERROR;
            break;
        }
        __dsb(_ARM64_BARRIER_SY);
        Count = (Answers[Read] >> 8) & 0xff;
        Error = Answers[Read + 2];
        if (Count < 3 || Read + Count > ADR_HFI_QUEUE_SIZE / sizeof(ULONG) || Error)
        {
            DPRINT1("qcomadreno: message %lu was answered %08lx %08lx %08lx\n", Index, Answers[Read],
                     Answers[Read + 1], Error);
            Status = STATUS_DEVICE_PROTOCOL_ERROR;
            break;
        }
        Read += Count;
        AnswerHeader[ADR_HFI_READ_INDEX] = Read;
    }
    ExFreePoolWithTag(Message, ADR_TAG);
    return Status;
}

NTSTATUS
AdrShadersOn(
    _Inout_ PADR_ADAPTER Adapter)
{
    AdrGmuWrite(Adapter, ADR_GMU_SPTPRAC_POWER, ADR_SPTPRAC_ON);
    return AdrGmuPoll(Adapter, ADR_GMU_SPTPRAC_STATUS, ADR_SPTPRAC_STATUS_MASK, ADR_SPTPRAC_STATUS_ON,
                      "shader power");
}

/* From reset until it takes requests. Its firmware and the power sequences are there */
static
NTSTATUS
AdrBootManager(
    _Inout_ PADR_ADAPTER Adapter)
{
    static const ADR_VALUE Start[] =
    {
        { ADR_GMU_GENERAL_7, 1 },
        { ADR_GMU_CM3_FW_INIT_RESULT, 0 },
        { ADR_GMU_CM3_BOOT_CONFIG, 2 },
        { ADR_GMU_HFI_QTBL_ADDR, ADR_KERNEL_BASE + ADR_HFI_OFFSET },
        { ADR_GMU_HFI_QTBL_INFO, 1 },
        { ADR_GMU_AHB_FENCE_RANGE_0, 0x800280a0 },
        { ADR_GMU_CM3_CFG, 0x4052 },
        { ADR_GMU_HFI_SFR_ADDR, ADR_GMU_CHIP_ID },
        { ADR_GMU_CP_MSG, (ADR_KERNEL_BASE + ADR_HFI_LOG_OFFSET) | 3 },
        { ADR_GMU_SYS_BUS_CONFIG, 1 },
        { ADR_GMU_ICACHE_CONFIG, 1 },
        { ADR_GMU_DCACHE_CONFIG, 1 },
        { ADR_GMU_INTER_FRAME_CTRL, 0x09c40400 },
        { ADR_GMU_RPMH_CTRL, 0xf11 },
        { ADR_GMU_CP_RESP, 0 },
        { ADR_GMU_CM3_SYSRESET, 0 },
    };
    ULONG Index;
    NTSTATUS Status;

    AdrHfiInitializeQueues((volatile ULONG *)(Adapter->Kernel + ADR_HFI_OFFSET));
    for (Index = 0; Index < RTL_NUMBER_OF(Start); ++Index)
        AdrGmuWrite(Adapter, Start[Index].Offset, Start[Index].Value);
    Status = AdrGmuPoll(Adapter, ADR_GMU_CM3_FW_INIT_RESULT, MAXULONG, ADR_MANAGER_STARTED,
                        "the management processor");
    if (!NT_SUCCESS(Status))
        return Status;

    AdrGmuWrite(Adapter, ADR_GMU_BOOT_SLUMBER_OPTION, 0);
    AdrGmuWrite(Adapter, ADR_GMU_GX_VOTE_IDX, 5);
    AdrGmuWrite(Adapter, ADR_GMU_MX_VOTE_IDX, 3);
    Status = AdrGmuRequest(Adapter, ADR_REQUEST_SLUMBER, ADR_ANSWER_SLUMBER, FALSE, "the graphics rail");
    if (!NT_SUCCESS(Status))
        return Status;
    Status = AdrShadersOn(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    AdrGmuWrite(Adapter, ADR_GMU_HFI_CTRL_INIT, 1);
    Status = AdrGmuPoll(Adapter, ADR_GMU_HFI_CTRL_STATUS, 1, 1, "the message queues");
    if (!NT_SUCCESS(Status))
        return Status;
    Status = AdrExchangeMessages(Adapter);
    AdrBankReportFault(Adapter, ADR_BANK_MANAGEMENT);
    return Status;
}

NTSTATUS
AdrStartManager(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    if (AdrGmuRead(Adapter, ADR_GMU_CM3_SYSRESET) != 1)
    {
        DPRINT1("qcomadreno: the management processor is already running\n");
        return STATUS_DEVICE_BUSY;
    }
    Status = AdrLoadManager(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    AdrBankStart(Adapter, ADR_BANK_MANAGEMENT, 5, &Adapter->ManagementSpace);
    AdrWritePowerSequences(Adapter);
    return AdrBootManager(Adapter);
}

NTSTATUS
AdrSetLevel(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ ULONG Level)
{
    ULONG Result;
    NTSTATUS Status;

    AdrGmuWrite(Adapter, ADR_GMU_DCVS_ACK_OPTION, 0);
    AdrGmuWrite(Adapter, ADR_GMU_DCVS_PERF_SETTING, 0x30000000 | Level);
    AdrGmuWrite(Adapter, ADR_GMU_DCVS_BW_SETTING, 0xff);
    Status = AdrGmuRequest(Adapter, ADR_REQUEST_LEVEL, ADR_ANSWER_LEVEL, FALSE, "a clock change");
    if (!NT_SUCCESS(Status))
        return Status;
    Result = AdrGmuRead(Adapter, ADR_GMU_DCVS_RETURN);
    if (Result)
    {
        DPRINT1("qcomadreno: clock level %lu was refused: %lx\n", Level, Result);
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    Adapter->Level = Level;
    Adapter->Report.CurrentFrequency = AdrGraphicsLevels[Level].KiloHertz * 1000;
    return STATUS_SUCCESS;
}

NTSTATUS
AdrKeepAwake(
    _Inout_ PADR_ADAPTER Adapter)
{
    return AdrGmuRequest(Adapter, ADR_REQUEST_AWAKE, ADR_ANSWER_AWAKE, TRUE, "keeping the graphics block awake");
}

/* All registers of the graphics block are lost. The management processor keeps its memory, but it takes requests only
 * after a new start. The translation banks stay on */
NTSTATUS
AdrPowerDown(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    AdrGmuWrite(Adapter, ADR_GMU_FROM_HOST_SET, 1UL << ADR_ANSWER_AWAKE);
    AdrSetBits(&Adapter->ClockController, ADR_GPUCC_GX_DOMAIN, ADR_GPUCC_DOMAIN_RETAIN);
    AdrGmuWrite(Adapter, ADR_GMU_SPTPRAC_POWER, ADR_SPTPRAC_OFF);
    Status = AdrGmuPoll(Adapter, ADR_GMU_SPTPRAC_STATUS, ADR_SPTPRAC_STATUS_OFF, ADR_SPTPRAC_STATUS_OFF,
                        "switching the shaders off");
    if (!NT_SUCCESS(Status))
        return Status;
    AdrGmuWrite(Adapter, ADR_GMU_BOOT_SLUMBER_OPTION, 1);
    Status = AdrGmuRequest(Adapter, ADR_REQUEST_SLUMBER, ADR_ANSWER_SLUMBER, FALSE, "slumber");
    if (NT_SUCCESS(Status))
        Status = AdrGmuPoll(Adapter, ADR_GMU_POWER_STATE, MAXULONG, ADR_POWER_STATE_SLUMBER, "the slumber state");
    AdrGmuWrite(Adapter, ADR_GMU_AHB_FENCE_CTRL, 0);
    if (!NT_SUCCESS(Status))
        return Status;
    AdrGmuWrite(Adapter, ADR_GMU_SEQUENCER_REQUEST, ADR_SEQUENCER_SLEEP);
    Status = AdrGmuPoll(Adapter, ADR_GMU_RSCC_STATUS, ADR_RSCC_STATUS_ASLEEP, ADR_RSCC_STATUS_ASLEEP,
                        "the power sequencer's sleep");
    AdrGmuWrite(Adapter, ADR_GMU_SEQUENCER_REQUEST, 0);
    if (!NT_SUCCESS(Status))
        return Status;
    AdrGmuWrite(Adapter, ADR_GMU_CM3_SYSRESET, 1);
    Adapter->Report.CurrentFrequency = 0;
    return STATUS_SUCCESS;
}

static
NTSTATUS
AdrWakeSequencer(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    /* It answers only if it sleeps */
    if (!(AdrGmuRead(Adapter, ADR_GMU_RSCC_STATUS) & ADR_RSCC_STATUS_ASLEEP))
        return STATUS_SUCCESS;
    AdrGmuWrite(Adapter, ADR_GMU_SEQUENCER_REQUEST, ADR_SEQUENCER_WAKE);
    Status = AdrGmuPoll(Adapter, ADR_GMU_SEQUENCER_ANSWER, ADR_SEQUENCER_WAKE, ADR_SEQUENCER_WAKE,
                        "the power sequencer");
    if (NT_SUCCESS(Status))
        Status = AdrGmuPoll(Adapter, ADR_GMU_RSCC_BUSY, MAXULONG, 0, "the end of the power sequence");
    AdrGmuWrite(Adapter, ADR_GMU_SEQUENCER_REQUEST, 0);
    return Status;
}

static
NTSTATUS
AdrBootAwake(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    Status = AdrBootManager(Adapter);
    if (NT_SUCCESS(Status))
        Status = AdrSetLevel(Adapter, max(Adapter->Level, 1));
    if (NT_SUCCESS(Status))
        Status = AdrKeepAwake(Adapter);
    return Status;
}

/* Also after an AdrPowerDown that failed half way */
NTSTATUS
AdrPowerUp(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    AdrGmuWrite(Adapter, ADR_GMU_CM3_SYSRESET, 1);
    Status = AdrWakeSequencer(Adapter);
    if (NT_SUCCESS(Status))
        Status = AdrBootAwake(Adapter);
    return Status;
}

/* For a management processor that got stuck. Its memory is kept even without power, so its firmware is still there */
NTSTATUS
AdrPowerCycle(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    AdrGmuWrite(Adapter, ADR_GMU_CM3_SYSRESET, 1);
    Status = AdrDomainOff(Adapter, ADR_GPUCC_GX_DOMAIN, ADR_GPUCC_GX_DOMAIN);
    /* Without power its state is lost, and the rail would never be granted again if it sleeps then */
    if (NT_SUCCESS(Status))
        Status = AdrWakeSequencer(Adapter);
    if (NT_SUCCESS(Status))
        Status = AdrDomainOff(Adapter, ADR_GPUCC_CX_DOMAIN, ADR_GPUCC_CX_STATUS);
    if (NT_SUCCESS(Status))
        Status = AdrPowerOn(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    AdrBankStart(Adapter, ADR_BANK_MANAGEMENT, 5, &Adapter->ManagementSpace);
    AdrWritePowerSequences(Adapter);
    return AdrBootAwake(Adapter);
}

/* The counter behind the command processor's own, which also runs while the graphics block is off */
ULONG64
AdrReadTime(
    _In_ PADR_ADAPTER Adapter)
{
    ULONG High, Low;

    do
    {
        High = AdrGmuRead(Adapter, ADR_GMU_TIME + 1);
        Low = AdrGmuRead(Adapter, ADR_GMU_TIME);
    } while (High != AdrGmuRead(Adapter, ADR_GMU_TIME + 1));
    return ((ULONG64)High << 32) | Low;
}
