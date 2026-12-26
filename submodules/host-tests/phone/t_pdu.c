/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Text messages in the form of the cellular network
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <libernt/debug.h>
#include <stdio.h>
#include <string.h>
#include <hostcheck.h>

#define CHECK(c) HOST_CHECK(c)
#undef ASSERT
#define ASSERT(c) HOST_CHECK(c)

#include "base/applications/phone/pdu.c"

static ULONG FromHex(const char *Text, UCHAR *Data)
{
    ULONG Count = 0;
    unsigned Value;

    for (; sscanf(Text, "%2x", &Value) == 1; Text += 2)
        Data[Count++] = (UCHAR)Value;
    return Count;
}

static BOOLEAN Same(const WCHAR *Text, const char *Expected)
{
    while (*Expected && *Text == (UCHAR)*Expected)
        ++Text, ++Expected;
    return !*Text && !*Expected;
}

/* Turns a sent message into the one the other side receives */
static ULONG Deliver(const UCHAR *Sent, ULONG Length, UCHAR *Received)
{
    ULONG Number = 2 + (Sent[3] + 1) / 2;

    Received[0] = Sent[1] & PDU_HAS_HEADER;
    memcpy(Received + 1, Sent + 3, Number + 2);
    memset(Received + 3 + Number, 0x11, 7);
    memcpy(Received + 10 + Number, Sent + 5 + Number, Length - 5 - Number);
    return Length + 5;
}

static void RoundTrip(const WCHAR *Text, ULONG Parts)
{
    static const WCHAR Number[] = { '+', '1', '5', '5', '5', '0', '1', '0', '0', 0 };
    UCHAR Pdu[PDU_MAXIMUM], Received[PDU_MAXIMUM + 5];
    WCHAR Whole[2000];
    PDU_MESSAGE Message;
    ULONG Part, Length, Used = 0, Index;

    CHECK(PduCountParts(Text) == Parts);
    for (Part = 0; Part < Parts; ++Part)
    {
        Length = PduEncode(Number, Text, 0x5a, Part, Pdu);
        CHECK(Length > 0 && Length <= 176);
        CHECK(PduDecode(Received, Deliver(Pdu, Length, Received), &Message));
        CHECK(Same(Message.Sender, "+15550100"));
        CHECK(Message.Part == Part + 1 && Message.PartCount == Parts);
        CHECK(Parts == 1 || Message.Reference == 0x5a);
        for (Index = 0; Message.Text[Index]; ++Index)
            Whole[Used++] = Message.Text[Index];
    }
    Whole[Used] = 0;
    CHECK(!memcmp(Whole, Text, (Used + 1) * sizeof(WCHAR)));
    CHECK(!PduEncode(Number, Text, 0, Parts, Pdu));
}

int main(void)
{
    static const WCHAR Hello[] = { 'h', 'e', 'l', 'l', 'o', 'h', 'e', 'l', 'l', 'o', 0 };
    static const WCHAR Number[] = { '+', '4', '6', '7', '0', '8', '2', '5', '1', '3', '5', '8', 0 };
    static const WCHAR Wide[] = { 'a', 0x20ac, 0x4f60, 0xd83d, 0xde00, 0 }, Special[] = { '[', 0x20ac, ']', 'e', 0xe9, '@', '\n', 0 };
    static const WCHAR Bad[] = { '1', 'x', 0 }, None[] = { '+', 0 };
    UCHAR Pdu[PDU_MAXIMUM], Expected[64];
    PDU_MESSAGE Message;
    WCHAR Long[1000];
    ULONG Length, Index, Round, Seed = 1;

    /* Widely published examples of both directions */
    Length = FromHex("040B911346610089F60000208062917314080CC8F71D14969741F977FD07", Pdu);
    CHECK(PduDecode(Pdu, Length, &Message));
    CHECK(Same(Message.Sender, "+31641600986"));
    CHECK(Same(Message.Text, "How are you?"));
    CHECK(Message.Year == 2002 && Message.Month == 8 && Message.Day == 26);
    CHECK(Message.Hour == 19 && Message.Minute == 37 && Message.Second == 41 && Message.ZoneMinutes == 0);
    CHECK(Message.Part == 1 && Message.PartCount == 1);
    CHECK(!PduDecode(Pdu, Length - 1, &Message));
    /* 24 quarters of an hour: the tens and the sign are in the lower half */
    Pdu[17] = 0x4a;
    CHECK(PduDecode(Pdu, Length, &Message) && Message.ZoneMinutes == -360);
    Pdu[17] = 0x42;
    CHECK(PduDecode(Pdu, Length, &Message) && Message.ZoneMinutes == 360);

    Length = PduEncode(Number, Hello, 0, 0, Pdu);
    CHECK(Length == FromHex("0001000B916407281553F800000AE8329BFD4697D9EC37", Expected) && !memcmp(Pdu, Expected, Length));
    CHECK(!PduEncode(Bad, Hello, 0, 0, Pdu));
    CHECK(!PduEncode(None, Hello, 0, 0, Pdu));

    RoundTrip(Hello, 1);
    RoundTrip(Wide, 1);
    RoundTrip(Special, 1);
    for (Index = 0; Index < 999; ++Index)
        Long[Index] = 'A' + Index % 26;
    Long[160] = 0;
    RoundTrip(Long, 1);
    Long[160] = 'x', Long[161] = 0;
    RoundTrip(Long, 2);
    Long[161] = 'x', Long[306] = 0;
    RoundTrip(Long, 2);
    /* The escape of the last letter of a part must stay with it */
    Long[306] = 'x', Long[152] = '{', Long[459] = 0;
    RoundTrip(Long, 4);
    for (Index = 0; Index < 200; Index += 2)
        Long[Index] = 0xd83d, Long[Index + 1] = 0xde00;
    Long[70] = 0;
    RoundTrip(Long, 1);
    Long[70] = 0xd83d, Long[200] = 0;
    RoundTrip(Long, 4);

    /* Nothing the network sends may reach past the message */
    for (Round = 0; Round < 300000; ++Round)
    {
        UCHAR Data[180];

        for (Index = 0; Index < sizeof(Data); ++Index)
        {
            Seed = Seed * 1103515245 + 12345;
            Data[Index] = (UCHAR)(Seed >> 16);
        }
        Data[0] &= 0xfc;
        Data[1] %= 24;
        Length = Data[179] % 179;
        memmove(Data + sizeof(Data) - Length, Data, Length);
        PduDecode(Data + sizeof(Data) - Length, Length, &Message);
    }
    return HOST_CHECK_DONE();
}
