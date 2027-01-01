/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Adreno driver stops the management processor with the graphics block and starts it again, without waiting for the system timer
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#include <hostrt.h>
#include <stdlib.h>

ULONG ModelRead(volatile ULONG *Register);
VOID ModelWrite(volatile ULONG *Register, ULONG Value);

#undef READ_REGISTER_ULONG
#undef WRITE_REGISTER_ULONG
#define READ_REGISTER_ULONG(Register)           ModelRead(Register)
#define WRITE_REGISTER_ULONG(Register, Value)   ModelWrite(Register, Value)
#define _ARM64_BARRIER_SY       15
#define __dsb(Kind)             ((VOID)(Kind))

#include "drivers/directx/qcomadreno/hfi.c"
#include "drivers/directx/qcomadreno/manager.c"

/* Dwords from the start of the graphics block, as in the public register description */
#define MODEL_RSC_REQUEST   0x23b07
#define MODEL_RSC_ANSWER    0x23b08
#define MODEL_RSC_STATUS    (0x23400 + 0x4)
#define MODEL_RSC_BUSY      (0x23400 + 0x101)

#define GMU_FIRST       0x1a000
#define GMU_DWORDS      0xa000
#define TICK_US         15625
#define ANSWER_US       100
#define CYCLES          50

static ADR_ADAPTER Adapter;
static ULONG Gmu[GMU_DWORDS], Clocks[0x1000], Gates[0x20000], Sequence[0x100], Controller[0x2000];
static ULONG Kernel[ADR_KERNEL_SIZE / sizeof(ULONG)];
static ULONGLONG Clock, AnswerTime;
static BOOLEAN Running, RailOn, Started, VotesOff, Silent, Stuck;
static ULONG Messages, Starts, LateAnswers, Loads, Cycles;

#define REG(Number) Gmu[(Number) - GMU_FIRST]

ULONG __cdecl DbgPrint(PCSTR Format, ...) { return 0; }
VOID NTAPI KeStallExecutionProcessor(ULONG Microseconds) { Clock += Microseconds; }
NTSTATUS NTAPI KeDelayExecutionThread(KPROCESSOR_MODE Mode, BOOLEAN Alertable, PLARGE_INTEGER Interval)
{
    Clock += TICK_US;
    return STATUS_SUCCESS;
}
LARGE_INTEGER NTAPI KeQueryPerformanceCounter(PLARGE_INTEGER Frequency)
{
    LARGE_INTEGER Now;

    if (Frequency)
        Frequency->QuadPart = 1000000;
    Now.QuadPart = (LONGLONG)Clock;
    return Now;
}
PVOID NTAPI ExAllocatePoolWithTag(POOL_TYPE Type, SIZE_T Bytes, ULONG Tag) { return calloc(1, Bytes); }
VOID NTAPI ExFreePoolWithTag(PVOID Memory, ULONG Tag) { free(Memory); }
VOID AdrBankStart(PADR_ADAPTER Owner, ULONG Bank, ULONG Stream, PADR_SPACE Space) { }
ULONG AdrBankReportFault(PADR_ADAPTER Owner, ULONG Bank) { return 0; }

NTSTATUS AdrReadFile(PCWSTR Name, PVOID *Data, PULONG Size)
{
    *Size = 16 * sizeof(ULONG);
    *Data = calloc(1, *Size);
    ++Loads;
    return STATUS_SUCCESS;
}

static VOID Answer(ULONG Bit)
{
    if (!Running || Silent || Stuck)
        return;
    REG(ADR_GMU_TO_HOST_STATUS) |= 1UL << Bit;
    AnswerTime = Clock + ANSWER_US;
}

static VOID AnswerMessage(VOID)
{
    volatile ULONG *Table = Kernel + ADR_HFI_OFFSET / sizeof(ULONG);
    volatile ULONG *Header = Table + ADR_HFI_HEADER_DWORDS + ADR_HFI_QUEUE_DWORDS;
    volatile ULONG *Answers = Table + 2 * ADR_HFI_QUEUE_SIZE / sizeof(ULONG);
    ULONG At = Header[ADR_HFI_WRITE_INDEX];

    HOST_CHECK_MSG(RailOn && REG(ADR_GMU_HFI_CTRL_STATUS), "message before the queues work");
    HOST_CHECK_MSG(At == Messages * 3, "the queues were not emptied for a new start");
    Answers[At] = 3 << 8;
    Answers[At + 1] = Answers[At + 2] = 0;
    Header[ADR_HFI_WRITE_INDEX] = At + 3;
    if (++Messages == ADR_HFI_MESSAGES)
        Started = TRUE;
}

static VOID Doorbell(ULONG Bits)
{
    if (Bits & (1UL << ADR_MESSAGE_BIT))
    {
        AnswerMessage();
        Answer(ADR_MESSAGE_BIT);
    }
    if (Bits & (1UL << ADR_REQUEST_AWAKE))
        Answer(ADR_ANSWER_AWAKE);
    if (Bits & (1UL << ADR_REQUEST_LEVEL))
    {
        HOST_CHECK_MSG(Started, "clock change by a management processor that was not started since it slept");
        Answer(ADR_ANSWER_LEVEL);
    }
    if ((Bits & (1UL << ADR_REQUEST_SLUMBER)) && Running && !Silent && !Stuck)
    {
        RailOn = !REG(ADR_GMU_BOOT_SLUMBER_OPTION);
        REG(ADR_GMU_POWER_STATE) = RailOn ? 0 : ADR_POWER_STATE_SLUMBER;
        /* The firmware switches this domain itself */
        Clocks[ADR_GPUCC_GX_DOMAIN / sizeof(ULONG)] = RailOn ? ADR_GPUCC_DOMAIN_ON : 1;
        if (!RailOn)
            Started = FALSE;
        Answer(ADR_ANSWER_SLUMBER);
    }
}

ULONG ModelRead(volatile ULONG *Register)
{
    if (Register == &REG(ADR_GMU_TO_HOST_STATUS) && Clock < AnswerTime)
    {
        ++LateAnswers;
        return 0;
    }
    return *Register;
}

VOID ModelWrite(volatile ULONG *Register, ULONG Value)
{
    ULONG Number;

    *Register = Value;
    if (Register == &Clocks[ADR_GPUCC_GMU_UPDATE / sizeof(ULONG)])
        *Register = 0;
    if (Register == &Clocks[ADR_GPUCC_GX_DOMAIN / sizeof(ULONG)] && (Value & 1))
    {
        HOST_CHECK_MSG(!Running, "the rail was taken from a running management processor");
        RailOn = FALSE;
        *Register &= ~ADR_GPUCC_DOMAIN_ON;
    }
    if (Register == &Clocks[ADR_GPUCC_CX_DOMAIN / sizeof(ULONG)])
    {
        if (Value & 1)
        {
            HOST_CHECK_MSG(!Running && !RailOn, "the management domain went off in use");
            ++Cycles;
            /* As measured on the phone: it stays stuck if its votes were still dropped */
            if (!VotesOff)
                Stuck = FALSE;
        }
        Clocks[ADR_GPUCC_CX_STATUS / sizeof(ULONG)] = (Value & 1) ? 0 : ADR_GPUCC_DOMAIN_ON;
    }
    if ((ULONG_PTR)Register < (ULONG_PTR)Gmu || (ULONG_PTR)Register >= (ULONG_PTR)Gmu + sizeof(Gmu))
        return;
    Number = (ULONG)(((ULONG_PTR)Register - (ULONG_PTR)Gmu) / sizeof(ULONG)) + GMU_FIRST;
    switch (Number)
    {
        case ADR_GMU_CM3_SYSRESET:
            if (Value)
            {
                HOST_CHECK_MSG(Stuck || (!RailOn && VotesOff), "stopped before its votes were gone");
                Running = FALSE;
                break;
            }
            HOST_CHECK_MSG(!Running, "started twice");
            HOST_CHECK_MSG(!VotesOff, "started without its power sequencer");
            HOST_CHECK_MSG(!REG(ADR_GMU_CM3_FW_INIT_RESULT), "the old result of a start was left");
            Running = TRUE;
            Started = FALSE;
            Messages = 0;
            ++Starts;
            REG(ADR_GMU_HFI_CTRL_STATUS) = 0;
            REG(ADR_GMU_CM3_FW_INIT_RESULT) = Silent ? 0 : ADR_MANAGER_STARTED;
            break;

        case ADR_GMU_FROM_HOST_SET:
            Doorbell(Value);
            break;

        case ADR_GMU_TO_HOST_CLEAR:
            REG(ADR_GMU_TO_HOST_STATUS) &= ~Value;
            break;

        case ADR_GMU_HFI_CTRL_INIT:
            REG(ADR_GMU_HFI_CTRL_STATUS) = 1;
            break;

        case ADR_GMU_SPTPRAC_POWER:
            REG(ADR_GMU_SPTPRAC_STATUS) = Value == ADR_SPTPRAC_OFF ? ADR_SPTPRAC_STATUS_OFF : ADR_SPTPRAC_STATUS_ON;
            break;

        case MODEL_RSC_REQUEST:
            if (Value & 1)
            {
                HOST_CHECK_MSG(!RailOn && Running, "the votes were dropped without slumber");
                VotesOff = TRUE;
                REG(MODEL_RSC_STATUS) = 1UL << 16;
            }
            if (Value & 2)
            {
                /* One that is awake does not answer */
                HOST_CHECK_MSG(VotesOff, "woke the power sequencer twice");
                if (!VotesOff)
                    break;
                VotesOff = FALSE;
                REG(MODEL_RSC_STATUS) = 0;
                REG(MODEL_RSC_ANSWER) = 2;
            }
            break;
    }
}

static VOID Prepare(VOID)
{
    RtlZeroMemory(&Adapter, sizeof(Adapter));
    RtlZeroMemory(Gmu, sizeof(Gmu));
    Adapter.GpuBase = 0;
    Adapter.GmuBase = GMU_FIRST * sizeof(ULONG);
    Adapter.Gmu.Base = (PUCHAR)Gmu;
    Adapter.Gmu.Size = sizeof(Gmu);
    Adapter.ClockController.Base = (PUCHAR)Clocks;
    Adapter.ClockController.Size = sizeof(Clocks);
    Adapter.GlobalClocks.Base = (PUCHAR)Gates;
    Adapter.GlobalClocks.Size = sizeof(Gates);
    Adapter.PowerSequence.Base = (PUCHAR)Sequence;
    Adapter.PowerSequence.Size = sizeof(Sequence);
    Adapter.PowerController.Base = (PUCHAR)Controller;
    Adapter.PowerController.Size = sizeof(Controller);
    Adapter.Kernel = (PUCHAR)Kernel;
    Clocks[ADR_GPUCC_CX_STATUS / sizeof(ULONG)] = ADR_GPUCC_DOMAIN_ON;
    REG(ADR_GMU_CM3_SYSRESET) = 1;
    Running = RailOn = Started = VotesOff = Silent = Stuck = FALSE;
    Starts = Loads = 0;
}

int main(void)
{
    ULONGLONG Before, Slowest = 0;
    ULONG Cycle;

    Prepare();
    HOST_CHECK(NT_SUCCESS(AdrPowerOn(&Adapter)));
    HOST_CHECK(NT_SUCCESS(AdrStartManager(&Adapter)));
    HOST_CHECK(NT_SUCCESS(AdrSetLevel(&Adapter, 4)));
    HOST_CHECK(NT_SUCCESS(AdrKeepAwake(&Adapter)));
    HOST_CHECK(Starts == 1 && Loads == 1);

    for (Cycle = 0; Cycle < CYCLES; ++Cycle)
    {
        HOST_CHECK(NT_SUCCESS(AdrPowerDown(&Adapter)));
        HOST_CHECK_MSG(!Running && VotesOff, "the management processor was left running");
        HOST_CHECK(!Adapter.Report.CurrentFrequency);
        Before = Clock;
        HOST_CHECK(NT_SUCCESS(AdrPowerUp(&Adapter)));
        Slowest = max(Slowest, Clock - Before);
        HOST_CHECK_MSG(Running && RailOn && Started, "the management processor was not started again");
        HOST_CHECK(Adapter.Report.CurrentFrequency);
        HOST_CHECK(NT_SUCCESS(AdrSetLevel(&Adapter, 1 + Cycle % 4)));
    }
    HOST_CHECK_MSG(Loads == 1, "its memory is kept, so the firmware must not be read again");
    HOST_CHECK(LateAnswers != 0);
    HOST_CHECK_MSG(Slowest < 5000, "waking took %llu us", Slowest);

    /* One that does not answer is no endless wait */
    Silent = TRUE;
    Before = Clock;
    HOST_CHECK(!NT_SUCCESS(AdrPowerDown(&Adapter)));
    HOST_CHECK(Clock - Before < 30000000);
    Silent = FALSE;

    /* One that got stuck works again after its power domain was off: awake, and after it slept */
    for (Cycle = 0; Cycle < 2; ++Cycle)
    {
        Prepare();
        HOST_CHECK(NT_SUCCESS(AdrPowerOn(&Adapter)));
        HOST_CHECK(NT_SUCCESS(AdrStartManager(&Adapter)));
        HOST_CHECK(NT_SUCCESS(AdrSetLevel(&Adapter, 4)));
        if (Cycle)
        {
            HOST_CHECK(NT_SUCCESS(AdrPowerDown(&Adapter)));
            Stuck = TRUE;
            HOST_CHECK(!NT_SUCCESS(AdrPowerUp(&Adapter)));
        }
        Stuck = TRUE;
        Cycles = 0;
        HOST_CHECK(NT_SUCCESS(AdrPowerCycle(&Adapter)));
        HOST_CHECK_MSG(Cycles == 1 && Running && RailOn && Started, "the management processor did not come back");
        HOST_CHECK(Loads == 1 && Adapter.Report.CurrentFrequency);
        HOST_CHECK(NT_SUCCESS(AdrPowerDown(&Adapter)));
        HOST_CHECK(NT_SUCCESS(AdrPowerUp(&Adapter)));
    }
    return HOST_CHECK_DONE();
}
