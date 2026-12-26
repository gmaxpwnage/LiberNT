/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Qualcomm Wi-Fi miniport reads beacons, compares abilities and builds the frames that join a network
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/network/dd/qcomwlan/networks.c"
#include "drivers/network/dd/qcomwlan/association.c"
#include <hostrt.h>

static const UCHAR Address[6] = { 0x02, 1, 2, 3, 4, 5 };
static const UCHAR Bssid[6] = { 0x10, 0x20, 0x30, 0x40, 0x50, 0x60 };

/* Name "abc", rates 1 2 5.5 11 (basic) 18 24 36 54, channel 6, rates 6 9 12 48, HT with two streams, WMM settings */
static const UCHAR Elements[] =
{
    0, 3, 'a', 'b', 'c',
    1, 8, 0x82, 0x84, 0x8b, 0x96, 36, 48, 72, 108,
    3, 1, 6,
    50, 4, 12, 18, 24, 96,
    45, 26, 0xef, 0x09, 0x17, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    221, 24, 0x00, 0x50, 0xf2, 2, 1, 1, 0x80, 0, 0x03, 0xa4, 0, 0, 0x27, 0xa4, 0, 0, 0x42, 0x43, 0x5e, 0, 0x62, 0x32, 0x2f, 0,
};

/* A channel of 80 MHz with the second half above, two streams with rates 0 to 9 */
static const UCHAR WideElements[] =
{
    61, 22, 157, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    191, 12, 0xb2, 0x59, 0x82, 0x0f, 0xea, 0xff, 0, 0, 0xea, 0xff, 0, 0,
    192, 5, 1, 155, 0, 0, 0,
};

BOOLEAN
QcwFindChannel(ULONG Frequency, PULONG Flags)
{
    *Flags = 0;
    return Frequency >= 5180 && Frequency <= 5825;
}

static ULONG
MakeBeacon(UCHAR *Frame, const UCHAR *Data, ULONG Length)
{
    QCW_BEACON *Beacon = (QCW_BEACON *)Frame;

    memset(Frame, 0, 1024);
    Beacon->Control[0] = QCW_FRAME_BEACON;
    memcpy(Beacon->Bssid, Bssid, 6);
    Beacon->Period = 100;
    Beacon->Capability = 0x0431;
    memcpy(Beacon->Elements, Data, Length);
    return FIELD_OFFSET(QCW_BEACON, Elements) + Length;
}

static void
TestParse(void)
{
    static const UCHAR Truncated[] = { 0, 3, 'a', 'b', 'c', 1, 200, 2 };
    static const UCHAR NoName[] = { 1, 1, 2 };
    UCHAR Frame[1024];
    QCW_NETWORK Network;
    ULONG Length = MakeBeacon(Frame, Elements, sizeof(Elements));

    HOST_CHECK(QcwParseNetwork(Frame, Length, 7, -40, &Network));
    HOST_CHECK(Network.Frequency == 2437 && Network.Signal == -40 && Network.BeaconPeriod == 100);
    HOST_CHECK(Network.SsidLength == 3 && !memcmp(Network.Ssid, "abc", 3) && !memcmp(Network.Bssid, Bssid, 6));
    HOST_CHECK(Network.ElementsLength == sizeof(Elements) && !memcmp(Network.Elements, Elements, sizeof(Elements)));
    HOST_CHECK(QcwParseNetwork(Frame, Length, 36, -40, &Network) && Network.Frequency == 5180);

    HOST_CHECK(!QcwParseNetwork(Frame, 35, 7, -40, &Network));
    Frame[0] = QCW_FRAME_AUTHENTICATE;
    HOST_CHECK(!QcwParseNetwork(Frame, Length, 7, -40, &Network));

    Length = MakeBeacon(Frame, Truncated, sizeof(Truncated));
    HOST_CHECK(QcwParseNetwork(Frame, Length, 1, -40, &Network) && Network.ElementsLength == 5);
    Length = MakeBeacon(Frame, NoName, sizeof(NoName));
    HOST_CHECK(!QcwParseNetwork(Frame, Length, 1, -40, &Network));
}

static void
TestList(void)
{
    static QCW_NETWORKS Networks;
    static QCW_NETWORK Network;
    ULONG Index;

    Network.SsidLength = 3;
    memcpy(Network.Ssid, "abc", 3);
    for (Index = 0; Index < QCW_MAXIMUM_NETWORKS; ++Index)
    {
        Network.Bssid[5] = (UCHAR)Index;
        Network.Signal = -90 + (LONG)(Index % 50);
        Network.LastSeen = Index;
        QcwAddNetwork(&Networks, &Network);
    }
    HOST_CHECK(Networks.Count == QCW_MAXIMUM_NETWORKS);
    HOST_CHECK(QcwFindNetwork(&Networks, (const UCHAR *)"abc", 3, NULL)->Signal == -41);
    HOST_CHECK(!QcwFindNetwork(&Networks, (const UCHAR *)"ab", 2, NULL));

    /* The weakest gives way, but not to a weaker one */
    Network.Bssid[5] = 200;
    Network.Signal = -95;
    QcwAddNetwork(&Networks, &Network);
    HOST_CHECK(!QcwFindNetwork(&Networks, (const UCHAR *)"abc", 3, Network.Bssid));
    Network.Signal = -30;
    QcwAddNetwork(&Networks, &Network);
    HOST_CHECK(Networks.Count == QCW_MAXIMUM_NETWORKS && QcwFindNetwork(&Networks, (const UCHAR *)"abc", 3, NULL)->Bssid[5] == 200);

    /* A beacon without the name does not take the name away */
    memset(Network.Ssid, 0, sizeof(Network.Ssid));
    Network.Signal = -35;
    QcwAddNetwork(&Networks, &Network);
    HOST_CHECK(QcwFindNetwork(&Networks, (const UCHAR *)"abc", 3, Network.Bssid)->Signal == -35);

    QcwForgetNetworks(&Networks, 90);
    for (Index = 0; Index < Networks.Count; ++Index)
        HOST_CHECK(Networks.List[Index].LastSeen >= 90);
    HOST_CHECK(Networks.Count == 7);
    HOST_CHECK(QcwChannelNumber(2437) == 6 && QcwChannelNumber(2484) == 14 && QcwChannelNumber(5180) == 36);
}

static void
TestAbilities(void)
{
    UCHAR Frame[1024];
    QCW_ABILITIES Abilities;
    QCW_NETWORK Network;

    HOST_CHECK(QcwParseNetwork(Frame, MakeBeacon(Frame, Elements, sizeof(Elements)), 6, -40, &Network));
    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    HOST_CHECK(Abilities.RateCount == 12 && Abilities.Rates[0] == 0x82 && Abilities.Rates[11] == 108);
    HOST_CHECK(Abilities.HtRateCount == 16 && Abilities.HtRates[15] == 15);
    HOST_CHECK(Abilities.HtCapability == 0x002c && Abilities.HtAggregation == 0x17);
    HOST_CHECK(Abilities.Priorities && Abilities.HasAccess);
    HOST_CHECK(Abilities.Access[0].Spacing == 3 && Abilities.Access[0].MinimumWindow == 15 && Abilities.Access[0].MaximumWindow == 1023 && !Abilities.Access[0].Burst);
    HOST_CHECK(Abilities.Access[3].Spacing == 2 && Abilities.Access[3].MinimumWindow == 3 && Abilities.Access[3].MaximumWindow == 7 && Abilities.Access[3].Burst == 1504);
    HOST_CHECK(QcwBestSpeed(&Abilities) == 144400000);

    QcwCompareAbilities(&Network, 1, TRUE, &Abilities);
    HOST_CHECK(Abilities.HtRateCount == 8 && QcwBestSpeed(&Abilities) == 72200000);
    QcwCompareAbilities(&Network, 0, TRUE, &Abilities);
    HOST_CHECK(!Abilities.HtRateCount && QcwBestSpeed(&Abilities) == 54000000);

    /* 5 GHz has no old rates, and HT needs priorities */
    Network.Frequency = 5180;
    Network.ElementsLength -= 26;
    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    HOST_CHECK(Abilities.RateCount == 8 && Abilities.Rates[0] == 12 && !Abilities.Priorities && !Abilities.HtRateCount);
}

static void
TestWidths(void)
{
    UCHAR Data[sizeof(Elements) + sizeof(WideElements)], Frame[1024];
    UCHAR *Second, *VhtWidth;
    QCW_ABILITIES Abilities;
    const UCHAR *Element;
    QCW_NETWORK Network;
    ULONG Length, Size;

    memcpy(Data, Elements, sizeof(Elements));
    memcpy(Data + sizeof(Elements), WideElements, sizeof(WideElements));
    HOST_CHECK(QcwParseNetwork(Frame, MakeBeacon(Frame, Data, sizeof(Data)), 157, -40, &Network) && Network.Frequency == 5785);
    Second = (UCHAR *)QcwFindElement(Network.Elements, Network.ElementsLength, QCW_ELEMENT_HT_OPERATION, &Size) + 1;
    VhtWidth = (UCHAR *)QcwFindElement(Network.Elements, Network.ElementsLength, QCW_ELEMENT_VHT_OPERATION, &Size);

    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    HOST_CHECK(Abilities.Width == 80 && Abilities.Center == 5775 && Abilities.VhtStreams == 2 && Abilities.HtCapability == 0x006e);
    HOST_CHECK(Abilities.Vht.Capability == 0x03800020 && Abilities.Vht.ReceiveRates == 0xfffa && Abilities.Vht.SendRates == 0xfffa);
    HOST_CHECK(QcwBestSpeed(&Abilities) == 866600000);
    Length = QcwBuildAssociation(Frame, Address, &Network, &Abilities, Address, 0);
    Element = QcwFindElement(Frame + 28, Length - 28, QCW_ELEMENT_HT_CAPABILITIES, &Size);
    HOST_CHECK(Element && Element[0] == 0x6e);
    Element = QcwFindElement(Frame + 28, Length - 28, QCW_ELEMENT_VHT_CAPABILITIES, &Size);
    HOST_CHECK(Element && Size == 12 && !memcmp(Element, "\x20\0\x80\x03\xfa\xff\0\0\xfa\xff\0\0", 12));

    QcwCompareAbilities(&Network, 1, TRUE, &Abilities);
    HOST_CHECK(Abilities.Width == 80 && Abilities.VhtStreams == 1 && Abilities.Vht.ReceiveRates == 0xfffe && QcwBestSpeed(&Abilities) == 433300000);

    /* An access point with 160 MHz has 80 MHz too */
    *VhtWidth = 2;
    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    HOST_CHECK(Abilities.Width == 80 && Abilities.Center == 5775);

    *VhtWidth = 0;
    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    HOST_CHECK(Abilities.Width == 40 && Abilities.Center == 5795 && Abilities.VhtStreams == 2 && QcwBestSpeed(&Abilities) == 400000000);
    *VhtWidth = 1;
    QcwCompareAbilities(&Network, 2, FALSE, &Abilities);
    HOST_CHECK(Abilities.Width == 40 && !Abilities.VhtStreams && QcwBestSpeed(&Abilities) == 300000000);

    /* No second half: 20 MHz, where VHT has one rate less */
    *Second = 0;
    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    HOST_CHECK(Abilities.Width == 20 && Abilities.Center == 5785 && Abilities.HtCapability == 0x002c && QcwBestSpeed(&Abilities) == 173400000);

    /* Channel 165: the channel of 80 MHz around it does not exist, and nothing above it is allowed */
    Network.Frequency = 5825;
    *Second = 3;
    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    HOST_CHECK(Abilities.Width == 40 && Abilities.Center == 5815);
    *Second = 1;
    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    HOST_CHECK(Abilities.Width == 20 && Abilities.Center == 5825);

    Network.Frequency = 5500;
    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    HOST_CHECK(Abilities.Width == 80 && Abilities.Center == 5530);

    /* 2.4 GHz stays narrow */
    Network.Frequency = 2437;
    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    HOST_CHECK(Abilities.Width == 20 && !Abilities.VhtStreams && QcwBestSpeed(&Abilities) == 144400000);

    /* An access point that lists no rates for VHT */
    Network.Frequency = 5785;
    memset((UCHAR *)QcwFindElement(Network.Elements, Network.ElementsLength, QCW_ELEMENT_VHT_CAPABILITIES, &Size) + 4, 0xff, 2);
    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    HOST_CHECK(Abilities.Width == 40 && !Abilities.VhtStreams);
}

static void
TestFrames(void)
{
    static const UCHAR Security[22] = { 48, 20, 1 };
    UCHAR Beacon[1024], Frame[QCW_MAXIMUM_JOIN_FRAME];
    const UCHAR *Element;
    QCW_ABILITIES Abilities;
    QCW_NETWORK Network;
    ULONG Length, Size;

    Length = QcwBuildAuthentication(Frame, Address, Bssid);
    HOST_CHECK(Length == 30 && Frame[0] == 0xb0 && !memcmp(Frame + 4, Bssid, 6) && !memcmp(Frame + 10, Address, 6) && !memcmp(Frame + 16, Bssid, 6));
    HOST_CHECK(!memcmp(Frame + 24, "\0\0\1\0\0\0", 6));
    Length = QcwBuildSignOff(Frame, Address, Bssid);
    HOST_CHECK(Length == 26 && Frame[0] == 0xc0 && Frame[24] == 3);

    HOST_CHECK(QcwParseNetwork(Beacon, MakeBeacon(Beacon, Elements, sizeof(Elements)), 6, -40, &Network));
    QcwCompareAbilities(&Network, 2, TRUE, &Abilities);
    Length = QcwBuildAssociation(Frame, Address, &Network, &Abilities, Security, sizeof(Security));
    HOST_CHECK(Length == 24 + 4 + 5 + 10 + 6 + 22 + 28 + 9);
    HOST_CHECK(Frame[0] == 0 && Frame[24] == 0x31 && Frame[25] == 0x04);
    Element = QcwFindElement(Frame + 28, Length - 28, QCW_ELEMENT_HT_CAPABILITIES, &Size);
    HOST_CHECK(Element && Size == 26 && Element[0] == 0x2c && Element[3] == 0xff && Element[4] == 0xff && !Element[5]);
    Element = QcwFindElement(Frame + 28, Length - 28, 48, &Size);
    HOST_CHECK(Element && Size == 20 && Element[0] == 1);

    /* The longest frame there can be */
    Network.SsidLength = QCW_MAXIMUM_SSID;
    Length = QcwBuildAssociation(Frame, Address, &Network, &Abilities, Security, sizeof(Security));
    HOST_CHECK(Length <= QCW_MAXIMUM_JOIN_FRAME);

    QcwCompareAbilities(&Network, 0, TRUE, &Abilities);
    Abilities.Priorities = FALSE;
    Length = QcwBuildAssociation(Frame, Address, &Network, &Abilities, Security, 0);
    HOST_CHECK(!QcwFindElement(Frame + 28, Length - 28, QCW_ELEMENT_HT_CAPABILITIES, &Size) && !QcwFindElement(Frame + 28, Length - 28, 48, &Size));
}

int
main(void)
{
    TestParse();
    TestList();
    TestAbilities();
    TestWidths();
    TestFrames();
    return HOST_CHECK_DONE();
}
