/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Exercise GENI FIFO boundaries and H4 command responses
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#define ASSERT assert
#include <stddef.h>
#include <string.h>
#include "h4.h"
#include "firmware.h"
#include "stream.h"

typedef uint32_t ULONG, *PULONG;
typedef uint8_t UCHAR;
typedef int NTSTATUS;
typedef uint64_t ULONGLONG;
#define KeQueryInterruptTime() Time
#define STATUS_SUCCESS 0
#define STATUS_IO_TIMEOUT -1
#define STATUS_DEVICE_DATA_ERROR -2
#define STATUS_DEVICE_PROTOCOL_ERROR -3
#define DPRINT1(...) ((void)0)
#define READ(Base, Offset) TestRead(Offset)
#define WRITE(Base, Offset, Value) ((void)0)
#define FdtDriverGetSystemIo() (&Io)

static ULONG Reads, Wakes, Words, Last, Tail;
static const ULONG *Queue;
static ULONGLONG Time;
static ULONG Backlog;

/* A sleep lasts a clock tick, in which the radio sends three words */
static void
Sleep(ULONG Delay)
{
    (void)Delay;
    Time += 156250;
    Words += Backlog < 3 ? Backlog : 3;
    Backlog -= Backlog < 3 ? Backlog : 3;
}
static const struct { void (*Sleep)(ULONG); } Io = {Sleep};
static int FailWrite;

static ULONG
TestRead(ULONG Offset)
{
    if (Offset == 0x804)
        return Words - Reads == 1 && !Backlog ? Last : Words - Reads;
    if (Offset == 0x780)
    {
        assert(Reads < Words);
        if (Queue)
            return Queue[Reads++];
        return Reads++ == 0 ? 0x01040e04 : Tail;
    }
    return 0;
}

static int
QcaWrite(PULONG Port, ULONG Word, ULONG Length)
{
    assert(Port);
    if (Length == 1 && Word == 0xfc)
        Wakes++;
    else
        assert(Length == 4 && Word == 0x0c0301);
    return !FailWrite;
}

#define QcaSend(Port, Data, Length) ((void)(Data), 1)
#include "qcah4_command.h"

static void
Check(const UCHAR *Data, ULONG Size, ULONG Opcode, QCA_RESULT Expected)
{
    QCA_EVENT Event = {0};
    ULONG Index;
    QCA_RESULT Result;

    for (Index = 0; Index < Size; Index++)
    {
        Result = QcaConsume(&Event, Data[Index], Opcode);
        assert(Result == (Index + 1 == Size ? Expected : QcaPending));
    }
    assert(Event.Used == 0);
}

static void
CheckFirmware(void)
{
    UCHAR Patch[28] = {1, 24, [14] = 3, [16] = 10, [18] = 1, 2};
    UCHAR Nvm[58] = {4, 54, 0, 0, 2, 46, 0, 0, 2, 0, 6, [26] = 17, 0, 3,
                     [40] = 17, [41] = 27, 0, 1, [54] = 3};
    UCHAR Mac[] = {1, 2, 3, 4, 5, 6};
    int Valid;
    unsigned int Index;

    assert(QcaPatchValid(Patch, sizeof(Patch), 10, 0x201));
    assert(!QcaPatchValid(Patch, sizeof(Patch), 10, 0x302));
    assert(!QcaPatchValid(Patch, sizeof(Patch) - 1, 10, 0x201));
    for (Index = 0; Index < sizeof(Nvm); ++Index)
    {
        Valid = QcaPrepareNvm(Nvm, Index, Mac);
        assert(!Valid);
    }
    Nvm[43] = 2;
    Valid = QcaPrepareNvm(Nvm, sizeof(Nvm), Mac);
    assert(!Valid && Nvm[20] == 0);
    Nvm[43] = 1;
    Valid = QcaPrepareNvm(Nvm, sizeof(Nvm), Mac);
    assert(Valid && !memcmp(Mac, Nvm + 20, 6));
    assert(Nvm[38] == 128 && Nvm[40] == 0 && Nvm[53] == 1);
}

static void
CheckStream(void)
{
    QCA_FRAME Frame = {0};
    const UCHAR Bytes[] = {0xfd, 0xfc, 0xfe, 4, 14, 1, 0xfd, 2, 1, 0, 0, 4};
    QCA_RX Result;
    unsigned int Index;

    for (Index = 0; Index < sizeof(Bytes); ++Index)
    {
        Result = QcaReceive(&Frame, Bytes[Index]);
        if (Index == 6)
        {
            assert(Result == QcaRxReady && Frame.Used == 3 && Frame.Data[2] == 0xfd);
            Frame.Type = 0;
        }
        else if (Index < 3)
            assert(Result == QcaRxWake + Index);
        else
            assert(Result == QcaRxMore);
    }
    for (Index = 0; Index < 1024; ++Index)
    {
        Result = QcaReceive(&Frame, 0xfe);
        assert(Result == (Index == 1023 ? QcaRxReady : QcaRxMore));
    }
    assert(Frame.Used == sizeof(Frame.Data));
    Frame.Type = 0;
    for (Index = 7; Index < sizeof(Bytes); ++Index)
        Result = QcaReceive(&Frame, Index == 10 ? 1 : Bytes[Index]);
    assert(Result == QcaRxError);
    Result = QcaReceive(&Frame, 0xfd);
    assert(Result == QcaRxError);
}

/* The radio puts its debug log between the answers, as ACL data */
static void
CheckLog(void)
{
    /* The answer to a reset, then a log packet of five bytes that starts in the same word */
    static const ULONG AfterAnswer[] = {0x01040e04, 0x02000c03, 0x00052edc, 0xfefd0404, 0x10};
    /* The log packet comes first */
    static const ULONG BeforeAnswer[] = {0x052edc02, 0xfd040400, 0x0e0410fe, 0x0c030104, 0};
    const UCHAR Empty[] = {2, 0xdc, 0x2e, 0, 0, 4, 14, 4, 1, 3, 12, 0};
    QCA_EVENT Event = {0};
    NTSTATUS Status;
    ULONG Port = 0;

    Check(Empty, sizeof(Empty), 0x0c03, QcaComplete);
    Wakes = 0;
    Reads = 0;
    Queue = AfterAnswer;
    Words = 5;
    Last = 0x90000001;
    Status = QcaCommand(&Port, 0x0c03, &Event);
    assert(Status == STATUS_SUCCESS);
    /* Nothing of the packet is left for whoever reads next */
    assert(Reads == Words && Event.Used == 0);
    assert(Event.Bytes[4] == 3 && Event.Bytes[5] == 12);

    Reads = 0;
    Queue = BeforeAnswer;
    Status = QcaCommand(&Port, 0x0c03, &Event);
    assert(Status == STATUS_SUCCESS);
    assert(Reads == Words && Event.Used == 0);
    /* Bytes of the log are not wake requests */
    assert(Wakes == 0);
    Queue = NULL;
    Reads = 0;
}

/* The answer comes after two long log packets */
static void
CheckLongLog(void)
{
    static ULONG Data[249];
    UCHAR *Bytes = (UCHAR *)Data;
    const UCHAR Answer[] = {4, 14, 4, 1, 3, 12, 0};
    QCA_EVENT Event = {0};
    NTSTATUS Status;
    ULONG Port = 0, Packet;

    for (Packet = 0; Packet < 2; ++Packet, Bytes += 493)
    {
        Bytes[0] = 2;
        Bytes[1] = 0xdc;
        Bytes[2] = 0x2e;
        Bytes[3] = 0xe8;
        Bytes[4] = 1;
    }
    memcpy(Bytes, Answer, sizeof(Answer));
    Queue = Data;
    Reads = Words = 0;
    Backlog = 249;
    Last = 0x90000001;
    Status = QcaCommand(&Port, 0x0c03, &Event);
    assert(Status == STATUS_SUCCESS);
    assert(Reads == 249 && Event.Used == 0);
    Queue = NULL;
    Reads = Words = 0;
}

int main(void)
{
    UCHAR Version[] = {4, 14, 12, 1, 1, 16, 0, 9, 1, 2, 9, 29, 0, 3, 4};
    UCHAR Maximum[258] = {4, 255, 255};
    UCHAR Failed[] = {4, 15, 4, 1, 1, 3, 12};
    UCHAR Reset[] = {0xfc, 0xfe, 4, 14, 4, 1, 3, 12, 0};
    NTSTATUS Status;
    ULONG Port = 0;
    QCA_EVENT Event = {0};

    UCHAR Soc[17] = {4, 255, 14, 0, 2, 10};
    CheckFirmware();
    CheckStream();
    CheckLog();
    CheckLongLog();
    Check(Soc, sizeof(Soc), 0xfc00, QcaComplete);
    assert(QcaGet32(Soc + 5) == 10);
    Check(Maximum, sizeof(Maximum), 0x1001, QcaPending);
    Check(Version, sizeof(Version), 0x1001, QcaComplete);
    Check(Version, sizeof(Version), 0x0c03, QcaPending);
    Check(Reset, sizeof(Reset), 0x0c03, QcaComplete);
    Reset[8] = 1;
    Check(Reset, sizeof(Reset), 0x0c03, QcaRejected);
    Check(Failed, sizeof(Failed), 0x0c03, QcaRejected);
    Version[4] = 3;
    Check(Version, sizeof(Version), 0x1003, QcaComplete);
    Version[4] = 5;
    Check(Version, sizeof(Version), 0x1005, QcaInvalid);
    Version[2]--;
    Check(Version, sizeof(Version) - 1, 0x1005, QcaComplete);
    Version[4] = 1;
    Check(Version, sizeof(Version) - 1, 0x1001, QcaInvalid);
    Words = 2;
    Last = 1;
    Tail = 0xfd000c03;
    Status = QcaCommand(&Port, 0x0c03, &Event);
    assert(Status == STATUS_SUCCESS);
    assert(Reads == 2);
    assert(Wakes == 1);

    Reads = 0;
    Last = 0xb0000001;
    Status = QcaCommand(&Port, 0x0c03, &Event);
    assert(Status == STATUS_SUCCESS);
    assert(Wakes == 1);
    assert(Event.Used == 0);

    Reads = 0;
    Last = 1;
    Tail = 0x04000c03;
    Status = QcaCommand(&Port, 0x0c03, &Event);
    assert(Status == STATUS_SUCCESS);
    assert(Event.Used == 1);
    assert(Event.Bytes[0] == 4);

    Event.Used = 0;
    Reads = 0;
    Words = 1;
    Last = 0xd0000001;
    Status = QcaCommand(&Port, 0x0c03, &Event);
    assert(Status == STATUS_DEVICE_DATA_ERROR);
    assert(Reads == 0);

    Words = 0;
    Status = QcaCommand(&Port, 0x0c03, &Event);
    assert(Status == STATUS_IO_TIMEOUT);
    FailWrite = 1;
    Words = 2;
    Status = QcaCommand(&Port, 0x0c03, &Event);
    assert(Status == STATUS_IO_TIMEOUT);
    assert(Reads == 0);
    return 0;
}
