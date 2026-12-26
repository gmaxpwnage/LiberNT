/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The ARP and DHCP answers of the Qualcomm cellular network adapter, and which frames it passes
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/network/dd/qcomcell/frames.c"
#include <hostrt.h>

static const QCN_LEASE Lease =
{
    { 2, 1, 1, 1, 1, 1 }, { 2, 1, 1, 1, 1, 2 }, { 10, 20, 30, 41 }, { 10, 20, 30, 42 }, { { 9, 9, 9, 1 }, { 9, 9, 9, 2 } }, 30, 1430
};
static UCHAR Frame[1514], Reply[QCN_REPLY_MAXIMUM];
static ULONG ReplyLength;

static
QCN_ACTION
Handle(ULONG Length)
{
    PUCHAR Exact = malloc(Length ? Length : 1);
    QCN_ACTION Action;

    /* So that the sanitizer sees a read behind the end */
    memcpy(Exact, Frame, Length);
    Action = QcnHandleFrame(&Lease, Exact, Length, Reply, &ReplyLength);
    free(Exact);
    return Action;
}

static
VOID
MakeArp(UCHAR Operation, UCHAR Target)
{
    static const UCHAR Start[6] = { 0, 1, 8, 0, 6, 4 };

    memset(Frame, 0, sizeof(Frame));
    memset(Frame, 0xff, 6);
    Frame[12] = 8;
    Frame[13] = 6;
    memcpy(Frame + 14, Start, 6);
    Frame[21] = Operation;
    memcpy(Frame + 22, Lease.Station, 6);
    memcpy(Frame + 28, Lease.Address, 4);
    memcpy(Frame + 38, Lease.Address, 4);
    Frame[41] = Target;
}

static
ULONG
MakeIp(UCHAR Protocol, ULONG Length)
{
    memset(Frame, 0, sizeof(Frame));
    Frame[12] = 8;
    Frame[14] = 0x45;
    Frame[16] = (UCHAR)((20 + Length) >> 8);
    Frame[17] = (UCHAR)(20 + Length);
    Frame[23] = Protocol;
    memcpy(Frame + 26, Lease.Address, 4);
    Frame[30] = Frame[31] = Frame[32] = Frame[33] = 8;
    return 14 + 20 + Length;
}

static
ULONG
MakeDhcp(UCHAR Kind, const UCHAR *Wanted)
{
    PUCHAR Message = Frame + 42, Options = Message + 240;
    ULONG Length = MakeIp(17, 8 + 260);

    memset(Frame + 26, 0, 4);
    memset(Frame + 30, 0xff, 4);
    Frame[35] = 68;
    Frame[37] = 67;
    Message[0] = Message[1] = 1;
    Message[2] = 6;
    memcpy(Message + 4, "\x12\x34\x56\x78", 4);
    memcpy(Message + 28, Lease.Station, 6);
    memcpy(Message + 236, QcnCookie, 4);
    *Options++ = 0;
    *Options++ = 53;
    *Options++ = 1;
    *Options++ = Kind;
    if (Wanted)
    {
        *Options++ = 50;
        *Options++ = 4;
        memcpy(Options, Wanted, 4);
        Options += 4;
    }
    *Options = 255;
    return Length;
}

static
const UCHAR *
Option(UCHAR Number, UCHAR Size)
{
    const UCHAR *Found = QcnFindOption(Reply + 42, ReplyLength - 42, Number, Size);

    return Found && Found[-1] == Size ? Found : NULL;
}

static
VOID
TestArp(VOID)
{
    MakeArp(1, 42);
    HOST_CHECK_MSG(Handle(42) == QcnReply, "no answer for the router");
    HOST_CHECK_MSG(ReplyLength == 42 && !memcmp(Reply, Lease.Station, 6) && !memcmp(Reply + 6, Lease.Router, 6), "wrong header");
    HOST_CHECK_MSG(Reply[21] == 2 && !memcmp(Reply + 22, Lease.Router, 6) && Reply[31] == 42, "wrong sender");
    HOST_CHECK_MSG(!memcmp(Reply + 32, Lease.Station, 6) && Reply[41] == 41, "wrong target");
    HOST_CHECK_MSG(Handle(41) == QcnDrop, "short request");
    /* The system looks for its own address to find another user of it */
    MakeArp(1, 41);
    HOST_CHECK_MSG(Handle(42) == QcnDrop, "the own address was answered");
    memset(Frame + 28, 0, 4);
    HOST_CHECK_MSG(Handle(42) == QcnDrop, "the probe of the own address was answered");
    MakeArp(2, 42);
    HOST_CHECK_MSG(Handle(42) == QcnDrop, "an answer was answered");
}

static
VOID
TestDhcp(VOID)
{
    static const UCHAR Other[4] = { 192, 168, 1, 5 };
    const UCHAR *Found;

    HOST_CHECK_MSG(Handle(MakeDhcp(1, Other)) == QcnReply, "no offer");
    Found = Option(53, 1);
    HOST_CHECK_MSG(Found && *Found == 2, "not an offer");
    HOST_CHECK_MSG(!memcmp(Reply + 42 + 16, Lease.Address, 4) && !memcmp(Reply + 42 + 4, "\x12\x34\x56\x78", 4), "wrong offer");
    HOST_CHECK_MSG(QcnSum(Reply + 14, 20) == 0, "wrong checksum");
    HOST_CHECK_MSG(QcnRead(Reply + 16) == ReplyLength - 14 && QcnRead(Reply + 38) == ReplyLength - 34, "wrong lengths");
    Found = Option(1, 4);
    HOST_CHECK_MSG(Found && !memcmp(Found, "\xff\xff\xff\xfc", 4), "wrong mask");
    Found = Option(3, 4);
    HOST_CHECK_MSG(Found && !memcmp(Found, Lease.Gateway, 4), "wrong router");
    Found = Option(6, 8);
    HOST_CHECK_MSG(Found && !memcmp(Found, Lease.NameServers, 8), "wrong name servers");
    Found = Option(26, 2);
    HOST_CHECK_MSG(Found && QcnRead(Found) == 1430, "wrong packet size");

    HOST_CHECK_MSG(Handle(MakeDhcp(3, Lease.Address)) == QcnReply && *Option(53, 1) == 5, "the address was not confirmed");
    HOST_CHECK_MSG(Option(51, 4) != NULL, "no lease time");
    HOST_CHECK_MSG(Handle(MakeDhcp(3, Other)) == QcnReply && *Option(53, 1) == 6 && !Option(1, 4), "an old address was not refused");
    HOST_CHECK_MSG(Handle(MakeDhcp(8, NULL)) == QcnReply && *Option(53, 1) == 5 && !Option(51, 4), "wrong answer to inform");
    HOST_CHECK_MSG(Handle(MakeDhcp(7, NULL)) == QcnDrop, "release was answered");
    MakeDhcp(1, NULL);
    Frame[42 + 28] ^= 1;
    HOST_CHECK_MSG(Handle(302) == QcnDrop, "a message of another station was answered");
}

static
VOID
TestForward(VOID)
{
    ULONG Length = MakeIp(17, 100);

    HOST_CHECK_MSG(Handle(Length) == QcnForward, "a packet was dropped");
    HOST_CHECK_MSG(Handle(Length + 6) == QcnForward, "a padded packet was dropped");
    HOST_CHECK_MSG(Handle(Length - 1) == QcnDrop, "a cut packet was passed");
    Frame[29] ^= 1;
    HOST_CHECK_MSG(Handle(Length) == QcnDrop, "a packet from another address was passed");
    Frame[29] ^= 1;
    Frame[30] = 239;
    HOST_CHECK_MSG(Handle(Length) == QcnDrop, "a packet to a group was passed");
    MakeIp(17, 100);
    Frame[12] = 0x86;
    Frame[13] = 0xdd;
    HOST_CHECK_MSG(Handle(Length) == QcnDrop, "IPv6 was passed");
}

static
VOID
TestDamaged(VOID)
{
    ULONG Round, Length, Index;

    srand(1);
    for (Round = 0; Round < 200000; ++Round)
    {
        if (Round & 1)
            Length = MakeDhcp((UCHAR)(rand() % 9), Lease.Address);
        else
            MakeArp(1, (UCHAR)rand()), Length = 42;
        for (Index = rand() % 6; Index; --Index)
            Frame[12 + rand() % (Length - 12)] = (UCHAR)rand();
        if (rand() & 1)
            Length = rand() % (Length + 1);
        if (Handle(Length) == QcnReply && (ReplyLength < 42 || ReplyLength > QCN_REPLY_MAXIMUM))
            HOST_CHECK_MSG(FALSE, "a reply of %u bytes", (unsigned int)ReplyLength);
    }
}

int
main(void)
{
    TestArp();
    TestDhcp();
    TestForward();
    TestDamaged();
    return HOST_CHECK_DONE();
}
