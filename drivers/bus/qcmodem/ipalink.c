/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Starts the packet engine and introduces it to the modem
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

/* Clock of the engine, from the command database of the chip: units of 40 kHz, valid and applied at once */
#define QCM_ENGINE_CLOCK            0x500a4
#define QCM_ENGINE_CLOCK_ON         (0x60000000UL | (75000 / 40))

#define QCM_IMAGE_ENGINE            15

/* Messages of the engine's service */
#define QCM_ENGINE_INSTANCE         0x101
#define QCM_ENGINE_REGISTER         0x20
#define QCM_ENGINE_DESCRIBE         0x21
#define QCM_ENGINE_COMPLETE         0x22
#define QCM_ENGINE_RULES            0x23
#define QCM_ENGINE_RULES_SET        0x24
#define QCM_ENGINE_MODEM_COMPLETE   0x35
#define QCM_ENGINE_PLATFORM_ANDROID 3

/* One of the modem's rules for outgoing packets: what it matches, then what to do */
#define QCM_RULES_TAG               0x15
#define QCM_RULE_SIZE               173
#define QCM_RULE_FAMILY             0
#define QCM_RULE_EQUATIONS          4
#define QCM_RULE_WORD_OFFSET        22
#define QCM_RULE_WORD_MASK          23
#define QCM_RULE_ACTION             154
#define QCM_RULE_HAS_TABLE          158
#define QCM_RULE_TABLE              159
#define QCM_RULE_ID                 168
#define QCM_RULE_FRAGMENTS          0x8000
#define QCM_RULE_WORD               0x0020      /* A word of the packet has a certain value */
#define QCM_RULE_VERSION_MASK       0xf0000000UL
#define QCM_RULES_MAXIMUM           64

/* Signals about the engine's clock */
#define QCM_ENGINE_CLOCK_KNOWN      1
#define QCM_ENGINE_CLOCK_RUNS       2

/* Call before the modem starts. Without the engine the modem works, but has no data connections. */
NTSTATUS
QcmEngineStart(
    _Inout_ PQCM_LINK Link)
{
    PIPA_DEVICE Ipa = &Link->Ipa;
    QCM_MEMORY Firmware, Scratch;
    NTSTATUS Status;

    if (!Ipa->Registers)
        return STATUS_NOT_FOUND;
    /* Registers without a clock stop the system */
    Status = QcmRequestPower(Link, QCM_ENGINE_CLOCK, QCM_ENGINE_CLOCK_ON);
    DPRINT("qcmodem: engine clock: 0x%08lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        Firmware.Address = Ipa->Firmware;
        Firmware.Physical = Ipa->FirmwarePhysical;
        Firmware.Size = IPA_FIRMWARE_SIZE;
        /* The shared memory is still free */
        Scratch.Address = Ipa->Shared;
        Scratch.Physical = Ipa->SharedPhysical;
        Scratch.Size = IPA_SHARED_SIZE;
        Status = QcmStartImage(Link, QCM_IMAGE_ENGINE, "ipa_fws", &Firmware, &Scratch);
    }
    DPRINT("qcmodem: engine firmware: 0x%08lx\n", Status);
    if (NT_SUCCESS(Status))
        Status = IpaConfigure(Ipa);
    DPRINT("qcmodem: engine registers: 0x%08lx\n", Status);
    if (NT_SUCCESS(Status))
        Status = IpaStart(Ipa);
    DPRINT1("qcmodem: packet engine start: 0x%08lx\n", Status);
    return Status;
}

/* The modem asks whether the engine has its clock, which it always has */
VOID
QcmEngineSignals(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Signals)
{
    DPRINT("qcmodem: engine signals %lx\n", Signals);
    if (Link->Ipa.Running)
        QcmLinkSignal(Link, QCM_ENGINE_CLOCK_KNOWN | QCM_ENGINE_CLOCK_RUNS);
}

static
ULONG
QcmReadWord(
    _In_reads_bytes_(4) const UCHAR *Data)
{
    return Data[0] | (Data[1] << 8) | (Data[2] << 16) | ((ULONG)Data[3] << 24);
}

/*
 * The modem says into which of its tables outgoing packets go. Used are the rules for fragments and for all packets of a family.
 * The others single out a few kinds for the same tables, or are for what never leaves this system, like DHCP.
 */
static
VOID
QcmEngineRules(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Size = 0, Count, Index, Equations, Family, Id, Used[2] = { 0 }, Pipe = IPA_END_TO_MODEM;
    IPA_RULE Rules[2][IPA_RULES_MAXIMUM];
    const UCHAR *List, *Rule;
    UCHAR Ids[1 + QCM_RULES_MAXIMUM * sizeof(ULONG)], None = 0;
    USHORT Installed = 0;
    QCM_QMI Message;
    USHORT Match;
    NTSTATUS Status = STATUS_SUCCESS;

    List = QcmQmiFind(Data, Length, QCM_RULES_TAG, 1, &Size);
    Count = List ? List[0] : 0;
    if (!Count || Count > QCM_RULES_MAXIMUM || Size != 1 + Count * QCM_RULE_SIZE)
    {
        DPRINT1("qcmodem: %lu packet rules in %lu bytes not understood\n", Count, Size);
        return;
    }

    Ids[0] = (UCHAR)Count;
    for (Index = 0; Index < Count; ++Index)
    {
        Rule = List + 1 + Index * QCM_RULE_SIZE;
        RtlCopyMemory(Ids + 1 + Index * sizeof(ULONG), Rule + QCM_RULE_ID, sizeof(ULONG));
        Family = QcmReadWord(Rule + QCM_RULE_FAMILY);
        Equations = Rule[QCM_RULE_EQUATIONS] | (Rule[QCM_RULE_EQUATIONS + 1] << 8);
        Id = QcmReadWord(Rule + QCM_RULE_ID);
        if (Equations == QCM_RULE_FRAGMENTS)
            Match = IPA_MATCH_FRAGMENTS;
        else if (Equations == QCM_RULE_WORD && !Rule[QCM_RULE_WORD_OFFSET] && QcmReadWord(Rule + QCM_RULE_WORD_MASK) == QCM_RULE_VERSION_MASK)
            Match = IPA_MATCH_ALL;
        else
            continue;
        if (Family > 1 || Used[Family] == IPA_RULES_MAXIMUM || QcmReadWord(Rule + QCM_RULE_ACTION) || !Rule[QCM_RULE_HAS_TABLE] ||
            QcmReadWord(Rule + QCM_RULE_TABLE) >= IpaLayout.ModemRoutes || Id >= 1023)
        {
            DPRINT1("qcmodem: packet rule %lu not understood\n", Index);
            continue;
        }
        Rules[Family][Used[Family]].Match = Match;
        Rules[Family][Used[Family]].Id = (USHORT)Id;
        Rules[Family][Used[Family]++].Table = QcmReadWord(Rule + QCM_RULE_TABLE);
    }
    for (Family = 0; Family < 2 && NT_SUCCESS(Status); ++Family)
        Status = IpaSetRules(&Link->Ipa, Family, Rules[Family], Used[Family]);
    DPRINT1("qcmodem: %lu and %lu packet rules: 0x%08lx\n", Used[0], Used[1], Status);
    if (!NT_SUCCESS(Status) || !Link->EnginePort)
        return;

    QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_ENGINE_RULES_SET);
    QcmQmiAdd(&Message, 0x01, &Pipe, sizeof(Pipe));
    QcmQmiAdd(&Message, 0x02, &Installed, sizeof(Installed));
    QcmQmiAdd(&Message, 0x03, &None, sizeof(None));
    QcmQmiAdd(&Message, 0x17, Ids, 1 + Count * sizeof(ULONG));
    QcmQmiSend(Link, Link->EngineAnswerPort, Link->EnginePort, &Message);
}

static
VOID
QcmEngineCheckReady(
    _Inout_ PQCM_LINK Link)
{
    QCM_QMI Message;

    if (!Link->EngineDescribed || !Link->EngineModemComplete || !Link->EngineListener || Link->EngineReady)
        return;
    QcmQmiStart(&Message, QCM_INDICATION, 0, QCM_ENGINE_COMPLETE);
    QcmQmiAddResult(&Message, TRUE);
    if (!NT_SUCCESS(QcmQmiSend(Link, Link->EngineLocalPort, Link->EngineListener, &Message)))
        return;
    Link->EngineReady = TRUE;
    DPRINT1("qcmodem: the modem uses the packet engine\n");
}

/* Requests of the modem */
static
VOID
QcmEngineRequest(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    USHORT Transaction, Id;
    QCM_QMI Message;
    UCHAR Kind;

    UNREFERENCED_PARAMETER(Context);
    if (!QcmQmiParse(Data, Length, &Kind, &Transaction, &Id) || Kind != QCM_REQUEST)
        return;
    DPRINT("qcmodem: engine request %x, %lu bytes\n", Id, Length);
    /* The modem crashes when it is told that a request has failed */
    QcmQmiStart(&Message, QCM_RESPONSE, Transaction, Id);
    QcmQmiAddResult(&Message, TRUE);
    QcmQmiSend(Link, LocalPort, RemotePort, &Message);
    if (Id == QCM_ENGINE_REGISTER)
        Link->EngineListener = RemotePort;
    else if (Id == QCM_ENGINE_MODEM_COMPLETE)
        Link->EngineModemComplete = TRUE;
    else if (Id == QCM_ENGINE_RULES)
        QcmEngineRules(Link, Data, Length);
    QcmEngineCheckReady(Link);
}

/* Answers of the modem */
static
VOID
QcmEngineAnswer(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    USHORT Transaction, Id;
    const UCHAR *Result;
    UCHAR Kind;

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(LocalPort);
    UNREFERENCED_PARAMETER(RemotePort);
    if (!QcmQmiParse(Data, Length, &Kind, &Transaction, &Id) || Kind != QCM_RESPONSE)
        return;
    Result = QcmQmiFind(Data, Length, QCM_TAG_RESULT, 4, NULL);
    if (!Result || Result[0] || Result[1])
    {
        DPRINT1("qcmodem: the modem refuses engine message %x, error %u\n", Id, Result ? Result[2] | (Result[3] << 8) : 0);
        return;
    }
    if (Id == QCM_ENGINE_DESCRIBE)
        Link->EngineDescribed = TRUE;
    QcmEngineCheckReady(Link);
}

VOID
QcmEngineOffer(
    _Inout_ PQCM_LINK Link)
{
    if (!Link->Ipa.Running)
        return;
    Link->EngineLocalPort = QcmRouterOpenPort(Link, QcmEngineRequest, NULL);
    QcmRouterOffer(Link, QCM_SERVICE_ENGINE, QCM_ENGINE_INSTANCE, Link->EngineLocalPort);
}

/* Tells the modem which parts of the engine's memory are its own */
VOID
QcmEngineArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port)
{
    static const UCHAR RouteTags[2][2] = { { 0x12, 0x13 }, { 0x1b, 0x1c } };
    static const UCHAR FilterTags[2][2] = { { 0x14, 0x15 }, { 0x1d, 0x1e } };
    ULONG Pair[2], Value, Index;
    QCM_QMI Message;
    UCHAR Skip = 0;

    if (!Link->Ipa.Running || Link->EngineDescribed)
        return;
    Link->EnginePort = Port;
    Link->EngineAnswerPort = QcmRouterOpenPort(Link, QcmEngineAnswer, NULL);
    if (!Link->EngineAnswerPort)
        return;

    QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_ENGINE_DESCRIBE);
    Value = QCM_ENGINE_PLATFORM_ANDROID;
    QcmQmiAdd(&Message, 0x10, &Value, sizeof(Value));
    Pair[0] = IpaLayout.Headers;
    Pair[1] = IpaLayout.Headers + IpaLayout.HeadersSize - 1;
    QcmQmiAdd(&Message, 0x11, Pair, sizeof(Pair));
    Pair[1] = IpaLayout.ModemRoutes - 1;
    for (Index = 0; Index < 2; ++Index)
    {
        Pair[0] = IpaLayout.Routes[Index];
        QcmQmiAdd(&Message, RouteTags[0][Index], Pair, sizeof(Pair));
        Pair[0] = IpaLayout.HashedRoutes[Index];
        QcmQmiAdd(&Message, RouteTags[1][Index], Pair, sizeof(Pair));
        QcmQmiAdd(&Message, FilterTags[0][Index], &IpaLayout.Filters[Index], sizeof(ULONG));
        QcmQmiAdd(&Message, FilterTags[1][Index], &IpaLayout.HashedFilters[Index], sizeof(ULONG));
    }
    Pair[0] = IpaLayout.Modem;
    Pair[1] = IpaLayout.ModemSize;
    QcmQmiAdd(&Message, 0x16, Pair, sizeof(Pair));
    Value = IPA_END_FROM_MODEM;
    QcmQmiAdd(&Message, 0x17, &Value, sizeof(Value));
    QcmQmiAdd(&Message, 0x18, &Skip, sizeof(Skip));
    Pair[0] = IpaLayout.ModemContexts;
    Pair[1] = IpaLayout.ModemContexts + IpaLayout.ModemContextsSize - 1;
    QcmQmiAdd(&Message, 0x19, Pair, sizeof(Pair));
    QcmQmiSend(Link, Link->EngineAnswerPort, Port, &Message);
}
