/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Qualcomm Wi-Fi miniport joins and leaves a network, against a firmware that this test plays
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/network/dd/qcomwlan/networks.c"
#include "drivers/network/dd/qcomwlan/association.c"
#include "drivers/network/dd/qcomwlan/commands.c"
#include "drivers/network/dd/qcomwlan/data.c"
#include "drivers/network/dd/qcomwlan/link.c"
#include <hostrt.h>

#define COMMANDS 1
#define DATA 2
#define PHYSICAL 0x100000000ULL

static const UCHAR Address[6] = { 0x02, 1, 2, 3, 4, 5 };
static const UCHAR Bssid[6] = { 0x10, 0x20, 0x30, 0x40, 0x50, 0x60 };
static const UCHAR Security[22] = { 48, 20, 1 };
static const UCHAR Elements[] =
{
    0, 3, 'a', 'b', 'c', 1, 8, 0x82, 0x84, 0x8b, 0x96, 36, 48, 72, 108,
    45, 26, 0xef, 0x09, 0x17, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    221, 24, 0x00, 0x50, 0xf2, 2, 1, 1, 0x80, 0, 0x03, 0xa4, 0, 0, 0x27, 0xa4, 0, 0, 0x42, 0x43, 0x5e, 0, 0x62, 0x32, 0x2f, 0,
};

static struct
{
    ULONG Endpoint, Length;
    ULONG Data[256];
} Sent[64];
static ULONG SentCount;
static struct { QCW_LINK_RESULT Result; USHORT Code; } Changes[16];
static ULONG ChangeCount, Failures, Received;
static BOOLEAN ReceivedEncrypted;
static QCW_DEVICE Device;
static QCW_NETWORK TestNetwork;
static UCHAR ReceiveMemory[QCW_RECEIVE_BUFFER_COUNT * QCW_RECEIVE_BUFFER_SIZE];
static struct { ULONG Offset, Length; BOOLEAN ToRadio; } LastSync, SyncBefore;

NTSTATUS
QcwServiceSend(PQCW_DEVICE D, ULONG Endpoint, const VOID *Data, ULONG Length)
{
    HOST_CHECK(SentCount < 64 && Length <= sizeof(Sent[0].Data));
    Sent[SentCount].Endpoint = Endpoint;
    Sent[SentCount].Length = Length;
    memcpy(Sent[SentCount++].Data, Data, Length);
    return STATUS_SUCCESS;
}

VOID QcwLinkChanged(PQCW_DEVICE D, QCW_LINK_RESULT Result, USHORT Code) { Changes[ChangeCount].Result = Result; Changes[ChangeCount++].Code = Code; }
VOID QcwFail(PQCW_DEVICE D, PCSTR Reason) { ++Failures; D->State = QcwFailed; }
VOID QcwStateChanged(PQCW_DEVICE D) { }
VOID QcwScanDone(PQCW_DEVICE D, BOOLEAN Success) { }
VOID QcwManagementFrame(PQCW_DEVICE D, ULONG Channel, LONG Signal, const UCHAR *Frame, ULONG Length) { }
VOID QcwDataFrame(PQCW_DEVICE D, BOOLEAN Encrypted, const UCHAR *Frame, ULONG Length) { ++Received; ReceivedEncrypted = Encrypted; }
VOID QcwSyncReceived(PQCW_DEVICE D, ULONG Offset, ULONG Length, BOOLEAN ToRadio) { SyncBefore = LastSync; LastSync.Offset = Offset; LastSync.Length = Length; LastSync.ToRadio = ToRadio; }
VOID QcwFreeMemory(PQCW_DEVICE D, PQCW_MEMORY Memory) { free(Memory->Address); }

BOOLEAN
QcwAllocateMemory(PQCW_DEVICE D, ULONG Size, PQCW_MEMORY Memory)
{
    Memory->Address = calloc(1, Size);
    Memory->Physical = PHYSICAL;
    Memory->Size = Size;
    return TRUE;
}

static void
Start(void)
{
    if (Device.DataMemory.Address)
        QcwDataStop(&Device);
    memset(&Device, 0, sizeof(Device));
    Device.State = QcwReady;
    Device.ReceiveMemory.Address = ReceiveMemory;
    Device.ReceiveMemory.Physical = 2 * PHYSICAL;
    Device.ReceiveMemory.Size = sizeof(ReceiveMemory);
    Device.CommandEndpoint = COMMANDS;
    Device.DataEndpoint = DATA;
    Device.Credits = 1000;
    Device.Capabilities.Chains = 2;
    Device.Capabilities.HighThroughput = 1;
    Device.Capabilities.VeryHighThroughput = 1;
    memcpy(Device.Address, Address, 6);
    HOST_CHECK(NT_SUCCESS(QcwDataStart(&Device)));
    memset(&TestNetwork, 0, sizeof(TestNetwork));
    memcpy(TestNetwork.Bssid, Bssid, 6);
    memcpy(TestNetwork.Ssid, "abc", 3);
    TestNetwork.SsidLength = 3;
    TestNetwork.Frequency = 2437;
    TestNetwork.BeaconPeriod = 100;
    TestNetwork.Capability = 0x0431;
    TestNetwork.ElementsLength = sizeof(Elements);
    memcpy(TestNetwork.Elements, Elements, sizeof(Elements));
    SentCount = ChangeCount = Failures = Received = 0;
}

/* The first command with this number, or NULL */
static const ULONG *
FindCommand(ULONG Id)
{
    ULONG Index;

    for (Index = 0; Index < SentCount; ++Index)
        if (Sent[Index].Endpoint == COMMANDS && Sent[Index].Data[0] == Id)
            return Sent[Index].Data;
    return NULL;
}

static void
Event(ULONG Id, USHORT Kind, const ULONG *Words, ULONG Count)
{
    ULONG Data[32];

    SentCount = 0;
    Data[0] = Id;
    Data[1] = (Count * 4) | ((ULONG)Kind << 16);
    memcpy(Data + 2, Words, Count * 4);
    QcwCommandEvent(&Device, (const UCHAR *)Data, 8 + Count * 4);
}

static void
Frame(UCHAR Kind, const USHORT *Fields, ULONG Count)
{
    UCHAR Data[64] = { 0 };
    PQCW_FRAME Header = (PQCW_FRAME)Data;

    SentCount = 0;
    Header->Control[0] = Kind;
    memcpy(Header->Destination, Address, 6);
    memcpy(Header->Source, Bssid, 6);
    memcpy(Header->Bssid, Bssid, 6);
    memcpy(Data + 24, Fields, Count * 2);
    QcwLinkFrame(&Device, Data, 24 + Count * 2);
}

static void
MapPeer(void)
{
    UCHAR Data[12] = { 3, 0, 1, 0, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60 };

    SentCount = 0;
    QcwDataMessage(&Device, Data, sizeof(Data));
}

static void
FrameSent(void)
{
    ULONG Words[5] = { Device.Link.LastFrame };

    Event(0x7006, 0x1a7, Words, 5);
}

static void
Join(BOOLEAN Secure)
{
    static const ULONG Started[4] = { 0, 0, 0, 0 };
    static const USHORT Authenticated[3] = { 0, 2, 0 }, Associated[3] = { 0x0431, 0, 0xc005 };
    const ULONG *Command;

    Start();
    HOST_CHECK(NT_SUCCESS(QcwJoin(&Device, &TestNetwork, Security, Secure ? sizeof(Security) : 0)));
    HOST_CHECK(QcwJoin(&Device, &TestNetwork, Security, 0) == STATUS_DEVICE_BUSY);
    Command = FindCommand(0x5003);
    /* The start block of 72 bytes, then the channel with its mode: 2.4 GHz HT20 */
    HOST_CHECK(Command && Command[1] == ((88u << 16) | 72) && Command[4] == 100 && Command[5] == 1);
    HOST_CHECK(Command && Command[20] == ((80u << 16) | 24) && Command[21] == 2437 && (Command[24] & 0x3f) == 5);

    Event(0x5001, 0x28, Started, 4);
    Command = FindCommand(0x6001);
    HOST_CHECK(Command && Command[1] == ((97u << 16) | 16) && !memcmp(Command + 3, Bssid, 6) && !Command[5]);
    MapPeer();
    Command = FindCommand(0x7008);
    HOST_CHECK(Command && Command[1] == ((422u << 16) | 28) && Command[6] == 1 && Command[7] == 30 && Command[8] == 32);
    HOST_CHECK(Command && Command[9] == ((17u << 16) | 32) && ((const UCHAR *)(Command + 10))[0] == 0xb0);
    HOST_CHECK(Device.SendFreeCount == QCW_SEND_BUFFER_COUNT - 1);
    FrameSent();
    HOST_CHECK(Device.SendFreeCount == QCW_SEND_BUFFER_COUNT && Device.Link.State == QcwLinkAuthenticating);

    Frame(0xb0, Authenticated, 3);
    Command = FindCommand(0x7008);
    HOST_CHECK(Command && ((const UCHAR *)(Command + 10))[0] == 0x00 && Command[8] == 64);
    FrameSent();
    Frame(0x10, Associated, 3);
    HOST_CHECK(Device.Link.State == QcwLinkUp && Device.Link.Id == 5 && ChangeCount == 1 && Changes[0].Result == QcwLinkJoined);
    HOST_CHECK(Device.Link.AnswerLength == 6);
    Command = FindCommand(0x500d);
    HOST_CHECK(Command && Command[1] == ((199u << 16) | 116) && Command[4] == 15 && Command[5] == 1023 && Command[6] == 3);
    Command = FindCommand(0x6005);
    HOST_CHECK(Command && Command[1] == ((101u << 16) | 76) && !memcmp(Command + 2, Bssid, 6) && Command[5] == 1 && Command[6] == 5);
    HOST_CHECK(Command && Command[7] == (0x1000 | 2 | 1 | (Secure ? 4u : 0)) && Command[13] == (8 | 4 | 1) && Command[14] == 2 && Command[16] == 5);
    HOST_CHECK(Command && Command[19] == 8 && Command[20] == 16 && ((const UCHAR *)(Command + 22))[0] == 0x82 && ((const UCHAR *)(Command + 22))[7] == 108);
    Command = FindCommand(0x5005);
    HOST_CHECK(Command && Command[1] == ((92u << 16) | 16) && Command[3] == 5 && !memcmp(Command + 4, Bssid, 6));
}

static void
TestWideJoin(void)
{
    static const UCHAR Wide[] = { 61, 2, 36, 1, 191, 12, 0x20, 0, 0x80, 0x03, 0xfa, 0xff, 0, 0, 0xfa, 0xff, 0, 0, 192, 5, 1, 42, 0, 0, 0 };
    static const USHORT Authenticated[3] = { 0, 2, 0 }, Associated[3] = { 0x0431, 0, 0xc005 };
    static const ULONG Started[4] = { 0 };
    const ULONG *Command, *Rates;
    ULONG Width;

    for (Width = 80; Width >= 40; Width /= 2)
    {
        Start();
        TestNetwork.Frequency = 5180;
        memcpy(TestNetwork.Elements + TestNetwork.ElementsLength, Wide, sizeof(Wide));
        TestNetwork.ElementsLength += sizeof(Wide);
        if (Width == 40)
            TestNetwork.Elements[TestNetwork.ElementsLength - 5] = 0;
        HOST_CHECK(NT_SUCCESS(QcwJoin(&Device, &TestNetwork, Security, sizeof(Security))));
        Command = FindCommand(0x5003);
        HOST_CHECK(Command && Command[21] == 5180 && Command[22] == (Width == 80 ? 5210 : 5190) && !Command[23] && Command[24] == (Width == 80 ? 10 : 6));
        Event(0x5001, 0x28, Started, 4);
        MapPeer();
        Frame(0xb0, Authenticated, 3);
        FrameSent();
        Frame(0x10, Associated, 3);
        Command = FindCommand(0x6005);
        HOST_CHECK(Command && Command[7] == (0x02003007 | (Width == 80 ? 0x04000000 : 0)) && Command[11] == 0xfffff && Command[13] == 0x0f);
        HOST_CHECK(Command && Command[14] == 2 && Command[15] == 0x03800020 && Command[16] == (Width == 80 ? 10 : 9));
        Rates = Command + 22 + ALIGN_UP_BY(Command[19], 4) / 4 + 1 + ALIGN_UP_BY(Command[20], 4) / 4;
        HOST_CHECK(Rates[0] == ((102u << 16) | 16) && !Rates[1] && Rates[2] == 0xfffa && !Rates[3] && Rates[4] == 0xfffa);
    }
}

static ULONG
CountAuthorize(void)
{
    ULONG Index, Count = 0;

    for (Index = 0; Index < SentCount; ++Index)
        if (Sent[Index].Endpoint == COMMANDS && Sent[Index].Data[0] == 0x6004 && Sent[Index].Data[5] == 3 && Sent[Index].Data[6] == 1)
            ++Count;
    return Count;
}

static void
TestJoin(void)
{
    static const UCHAR Key[QCW_KEY_LENGTH] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    ULONG Installed[6] = { 0 };
    const ULONG *Command;

    Join(FALSE);
    HOST_CHECK(CountAuthorize() == 1);

    Join(TRUE);
    HOST_CHECK(CountAuthorize() == 0 && !Device.Link.Encrypted);
    SentCount = 0;
    HOST_CHECK(NT_SUCCESS(QcwSetKey(&Device, FALSE, 0, Key)) && Device.Link.Encrypted);
    Command = FindCommand(0x5009);
    HOST_CHECK(Command && Command[1] == ((96u << 16) | 92) && !memcmp(Command + 3, Bssid, 6) && !Command[5] && !Command[6] && Command[7] == 4);
    HOST_CHECK(Command && Command[22] == 16 && !Command[23] && !Command[24] && Command[25] == ((17u << 16) | 16) && !memcmp(Command + 26, Key, 16));
    Event(0x5003, 0x2a, Installed, 6);
    HOST_CHECK(CountAuthorize() == 1);
    SentCount = 0;
    HOST_CHECK(NT_SUCCESS(QcwSetKey(&Device, TRUE, 2, Key)));
    Command = FindCommand(0x5009);
    HOST_CHECK(Command && Command[5] == 2 && Command[6] == 1);
    Installed[3] = 2;
    Installed[4] = 1;
    Event(0x5003, 0x2a, Installed, 6);
    HOST_CHECK(CountAuthorize() == 0);
}

static void
CheckRemoved(void)
{
    static const ULONG Stopped[1] = { 0 };

    HOST_CHECK(Device.Link.State == QcwLinkStopping && FindCommand(0x6002) && FindCommand(0x5006));
    Event(0x5002, 0x29, Stopped, 1);
    HOST_CHECK(Device.Link.State == QcwLinkIdle && Changes[ChangeCount - 1].Result == QcwLinkLeft && !Failures);
}

static void
TestLeave(void)
{
    static const USHORT Reason[1] = { 15 };
    static const ULONG LostBeacons[2] = { 0, 2 };

    Join(TRUE);
    SentCount = 0;
    QcwLeave(&Device);
    HOST_CHECK(Device.Link.State == QcwLinkSigningOff && FindCommand(0x7008) && !FindCommand(0x5006));
    FrameSent();
    HOST_CHECK(FindCommand(0x5007));
    CheckRemoved();
    HOST_CHECK(QcwSetKey(&Device, FALSE, 0, Security) == STATUS_INVALID_DEVICE_STATE);

    /* Without an answer about the last frame */
    Join(TRUE);
    QcwLeave(&Device);
    SentCount = 0;
    HostSetInterruptTime(HostGetInterruptTime() + QCW_SIGN_OFF_TIME);
    QcwLinkTick(&Device);
    CheckRemoved();

    Join(TRUE);
    Frame(0xc0, Reason, 1);
    HOST_CHECK(ChangeCount == 2 && Changes[1].Result == QcwLinkDropped && Changes[1].Code == 15);
    CheckRemoved();

    Join(TRUE);
    Event(0xb001, 48, LostBeacons, 2);
    HOST_CHECK(ChangeCount == 2 && Changes[1].Result == QcwLinkNoAnswer);
    CheckRemoved();
}

/* What the last command about power saving says, or MAXULONG without one */
static ULONG
PowerMode(void)
{
    ULONG Index, Mode = MAXULONG;

    for (Index = 0; Index < SentCount; ++Index)
        if (Sent[Index].Endpoint == COMMANDS && Sent[Index].Data[0] == 0x9001)
        {
            HOST_CHECK(Sent[Index].Data[1] == ((108u << 16) | 8) && !Sent[Index].Data[2]);
            Mode = Sent[Index].Data[3];
        }
    return Mode;
}

static void
TestPower(void)
{
    static const UCHAR Key[QCW_KEY_LENGTH] = { 1 };
    static const ULONG Installed[6] = { 0 }, Started[4] = { 0 }, NotStarted[4] = { 0, 0, 0, 3 }, Stopped[1] = { 0 };
    static const USHORT Authenticated[3] = { 0, 2, 0 }, Associated[3] = { 0x0431, 0, 0xc005 };
    ULONG Saving;

    for (Saving = 0; Saving <= 1; ++Saving)
    {
        /* The radio sleeps without a network, whatever is wanted */
        Start();
        HOST_CHECK(NT_SUCCESS(QcwSetDefaults(&Device)) && PowerMode() == 1);
        SentCount = 0;
        HOST_CHECK(NT_SUCCESS(QcwSetPowerSaving(&Device, (BOOLEAN)Saving)) && PowerMode() == MAXULONG);

        /* It is on for all frames of the handshake */
        HOST_CHECK(NT_SUCCESS(QcwJoin(&Device, &TestNetwork, Security, sizeof(Security))) && PowerMode() == 0);
        Event(0x5001, 0x28, Started, 4);
        MapPeer();
        Frame(0xb0, Authenticated, 3);
        FrameSent();
        Frame(0x10, Associated, 3);
        HOST_CHECK(Device.Link.State == QcwLinkUp && PowerMode() == MAXULONG);
        HOST_CHECK(NT_SUCCESS(QcwSetKey(&Device, FALSE, 0, Key)));
        Event(0x5003, 0x2a, Installed, 6);
        HOST_CHECK(PowerMode() == (Saving ? 1 : MAXULONG));

        SentCount = 0;
        HOST_CHECK(NT_SUCCESS(QcwSetPowerSaving(&Device, !Saving)) && PowerMode() == !Saving);
        SentCount = 0;
        HOST_CHECK(NT_SUCCESS(QcwSetPowerSaving(&Device, !Saving)) && PowerMode() == MAXULONG);
        HOST_CHECK(NT_SUCCESS(QcwSetPowerSaving(&Device, FALSE)));

        QcwLeave(&Device);
        FrameSent();
        Event(0x5002, 0x29, Stopped, 1);
        HOST_CHECK(Device.Link.State == QcwLinkIdle && PowerMode() == 1);
    }

    SentCount = 0;
    HOST_CHECK(NT_SUCCESS(QcwJoin(&Device, &TestNetwork, Security, 0)) && PowerMode() == 0);
    Event(0x5001, 0x28, NotStarted, 4);
    HOST_CHECK(Device.Link.State == QcwLinkIdle && PowerMode() == 1);

    /* A radio that is not ready gets the mode later */
    Start();
    Device.State = QcwFailed;
    HOST_CHECK(NT_SUCCESS(QcwSetPowerSaving(&Device, TRUE)) && PowerMode() == MAXULONG && Device.PowerSaving);
}

static void
TestRefusal(void)
{
    static const ULONG Started[4] = { 0 }, NotStarted[4] = { 0, 0, 0, 3 };
    static const USHORT Refused[3] = { 0, 2, 17 };
    ULONG Attempt;

    Start();
    QcwJoin(&Device, &TestNetwork, Security, 0);
    Event(0x5001, 0x28, NotStarted, 4);
    HOST_CHECK(Device.Link.State == QcwLinkIdle && ChangeCount == 1 && Changes[0].Result == QcwLinkBroken);

    Start();
    QcwJoin(&Device, &TestNetwork, Security, 0);
    Event(0x5001, 0x28, Started, 4);
    MapPeer();
    Frame(0xb0, Refused, 3);
    HOST_CHECK(ChangeCount == 1 && Changes[0].Result == QcwLinkRefused && Changes[0].Code == 17 && !FindCommand(0x5007));
    CheckRemoved();

    /* The access point never answers */
    Start();
    QcwJoin(&Device, &TestNetwork, Security, 0);
    Event(0x5001, 0x28, Started, 4);
    MapPeer();
    for (Attempt = 1; Attempt < QCW_ATTEMPTS; ++Attempt)
    {
        SentCount = 0;
        QcwLinkTick(&Device);
        HOST_CHECK(!SentCount);
        HostSetInterruptTime(HostGetInterruptTime() + QCW_ANSWER_TIME);
        QcwLinkTick(&Device);
        HOST_CHECK(FindCommand(0x7008) && !ChangeCount);
    }
    HostSetInterruptTime(HostGetInterruptTime() + QCW_ANSWER_TIME);
    QcwLinkTick(&Device);
    HOST_CHECK(ChangeCount == 1 && Changes[0].Result == QcwLinkNoAnswer);
    CheckRemoved();

    /* The firmware never answers */
    Start();
    QcwJoin(&Device, &TestNetwork, Security, 0);
    HostSetInterruptTime(HostGetInterruptTime() + QCW_FIRMWARE_TIME);
    QcwLinkTick(&Device);
    HOST_CHECK(Failures == 1);

    Start();
    TestNetwork.Frequency = 4000;
    HOST_CHECK(QcwJoin(&Device, &TestNetwork, Security, 0) == STATUS_NOT_SUPPORTED);
}

static void
TestData(void)
{
    UCHAR Confirmation[8] = { 7, 0, 2, 0, 0, 0, 0xff, 0xff };
    PQCW_DATA_MEMORY Memory;
    const UCHAR *Message;
    ULONG64 Physical;
    ULONG Entry, Count;
    PUCHAR Buffer;

    Join(TRUE);
    Memory = (PQCW_DATA_MEMORY)Device.DataMemory.Address;
    SentCount = 0;
    Buffer = QcwDataReserve(&Device, &Entry, &Physical);
    HOST_CHECK(Buffer && Physical == PHYSICAL + (ULONG64)(Buffer - Device.DataMemory.Address));
    memset(Buffer, 0x5a, 1000);
    HOST_CHECK(NT_SUCCESS(QcwDataSend(&Device, Entry, 1000, FALSE)));
    Message = (const UCHAR *)Sent[0].Data;
    HOST_CHECK(SentCount == 1 && Sent[0].Endpoint == DATA && Sent[0].Length == 72);
    HOST_CHECK(Message[0] == 1 && Message[1] == (1 | 4 | (1 << 5)) && *(const USHORT *)(Message + 2) == 0x0800);
    HOST_CHECK(*(const USHORT *)(Message + 4) == 1000 && *(const USHORT *)(Message + 6) == Entry && *(const ULONG *)(Message + 16) == 0xffff);
    HOST_CHECK(*(const ULONG64 *)(Message + 8) == PHYSICAL + (ULONG64)((PUCHAR)&Memory->SendEntries[Entry] - Device.DataMemory.Address));
    HOST_CHECK(Memory->SendEntries[Entry].Pieces[0].PhysicalLow == (ULONG)Physical && Memory->SendEntries[Entry].Pieces[0].PhysicalHigh == 1 &&
               Memory->SendEntries[Entry].Pieces[0].Length == 1000);

    /* The second number was never given out */
    Confirmation[4] = (UCHAR)Entry;
    Confirmation[5] = (UCHAR)(Entry >> 8);
    QcwDataMessage(&Device, Confirmation, sizeof(Confirmation));
    HOST_CHECK(Device.SendFreeCount == QCW_SEND_BUFFER_COUNT);
    QcwDataMessage(&Device, Confirmation, sizeof(Confirmation));
    HOST_CHECK(Device.SendFreeCount == QCW_SEND_BUFFER_COUNT);

    for (Count = 0; QcwDataReserve(&Device, &Entry, &Physical); ++Count)
        ;
    HOST_CHECK(Count == QCW_SEND_BUFFER_COUNT);
}

static void
Arrive(ULONG64 Physical, USHORT Length)
{
    UCHAR Data[sizeof(QCW_DATA_ARRIVED) + sizeof(QCW_DATA_ARRIVED_ENTRY)] = { QCW_DATA_RECEIVED };

    ((QCW_DATA_ARRIVED *)Data)->Count = 1;
    ((QCW_DATA_ARRIVED_ENTRY *)(Data + sizeof(QCW_DATA_ARRIVED)))->Physical = Physical;
    ((QCW_DATA_ARRIVED_ENTRY *)(Data + sizeof(QCW_DATA_ARRIVED)))->Length = Length;
    QcwDataMessage(&Device, Data, sizeof(Data));
}

static void
TestArrival(void)
{
    const ULONG Offset = 7 * QCW_RECEIVE_BUFFER_SIZE;
    PQCW_DATA_MEMORY Memory;
    ULONG Index;

    Join(TRUE);
    Memory = (PQCW_DATA_MEMORY)Device.DataMemory.Address;
    Index = Memory->Index;
    HOST_CHECK(Index == QCW_RECEIVE_BUFFER_COUNT - 1 && Memory->Ring[7] == 2 * PHYSICAL + Offset);
    *(ULONG *)(ReceiveMemory + Offset + QCW_FRAME_ATTENTION) = QCW_ATTENTION_DONE;
    *(ULONG *)(ReceiveMemory + Offset + QCW_MSDU_END_FLAGS) = QCW_MSDU_FIRST;
    Arrive(2 * PHYSICAL + Offset, 1000);
    HOST_CHECK(Received == 1 && ReceivedEncrypted);
    /* All that the radio wrote is made visible first. The buffer goes back with an empty first part. */
    HOST_CHECK(SyncBefore.Offset == Offset && SyncBefore.Length == QCW_FRAME_PAYLOAD + 1000 && !SyncBefore.ToRadio);
    HOST_CHECK(LastSync.Offset == Offset && LastSync.Length == QCW_FRAME_ATTENTION + 4 && LastSync.ToRadio);
    HOST_CHECK(Memory->Ring[Index] == 2 * PHYSICAL + Offset && Memory->Index == ((Index + 1) & (QCW_RECEIVE_BUFFER_COUNT - 1)));
    HOST_CHECK(!*(ULONG *)(ReceiveMemory + Offset + QCW_FRAME_ATTENTION));

    /* Not finished, and longer than a buffer */
    Arrive(2 * PHYSICAL + Offset, 1000);
    *(ULONG *)(ReceiveMemory + Offset + QCW_FRAME_ATTENTION) = QCW_ATTENTION_DONE;
    Arrive(2 * PHYSICAL + Offset, 0xffff);
    HOST_CHECK(Received == 1 && SyncBefore.Length == QCW_RECEIVE_BUFFER_SIZE && !Failures);

    Arrive(2 * PHYSICAL + Offset + 1, 1000);
    HOST_CHECK(Failures == 1);
    Join(TRUE);
    Arrive(2 * PHYSICAL + sizeof(ReceiveMemory), 1000);
    HOST_CHECK(Failures == 1);
    Join(TRUE);
    Arrive(2 * PHYSICAL - QCW_RECEIVE_BUFFER_SIZE, 1000);
    HOST_CHECK(Failures == 1 && !Received);
}

int
main(void)
{
    HostSetInterruptTime(100 * QCW_MILLISECOND);
    TestJoin();
    TestWideJoin();
    TestLeave();
    TestPower();
    TestRefusal();
    TestData();
    TestArrival();
    return HOST_CHECK_DONE();
}
