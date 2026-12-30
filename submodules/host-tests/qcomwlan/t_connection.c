/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the Qualcomm Wi-Fi miniport reports to the system about a connection, and which frames it passes
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/network/dd/qcomwlan/connection.c"
#include "drivers/network/dd/qcomwlan/traffic.c"
#include <hostrt.h>

static QCW_ADAPTER Adapter;
static QCW_NETWORK TestNetwork;
static NDIS_STATUS Reports[16];
static ULONG LastStatus, ReportCount, Joins, Leaves, Scans, SentFrames, SentPlain, Completed, Indicated;
static NDIS_STATUS CompletedStatus;
static BOOLEAN Known;
static UCHAR SendBuffer[QCW_SEND_BUFFER_SIZE];
static PNET_BUFFER_LIST Up;

VOID QcwQueueWork(PQCW_ADAPTER A, ULONG Work) { A->Work |= Work; }
NTSTATUS QcwScan(PQCW_DEVICE Device) { ++Scans; Device->Scanning = TRUE; return STATUS_SUCCESS; }
VOID QcwLeave(PQCW_DEVICE Device) { ++Leaves; Device->Link.State = QcwLinkStopping; }
NTSTATUS QcwSetKey(PQCW_DEVICE Device, BOOLEAN Group, ULONG Index, const UCHAR *Key) { Device->Link.Encrypted = TRUE; return STATUS_SUCCESS; }
ULONG64 QcwBestSpeed(const QCW_ABILITIES *Abilities) { return 54000000; }
const QCW_NETWORK *QcwFindNetwork(const QCW_NETWORKS *N, const UCHAR *Ssid, ULONG Length, const UCHAR *Bssid) { return Known ? &TestNetwork : NULL; }
VOID QcwDataRelease(PQCW_DEVICE Device, ULONG Entry) { }

NTSTATUS
QcwJoin(PQCW_DEVICE Device, const QCW_NETWORK *Wanted, const UCHAR *Security, ULONG Length)
{
    ++Joins;
    Device->Link.State = QcwLinkStarting;
    Device->Link.Network = *Wanted;
    Device->Link.SecurityLength = Length;
    Device->Link.RequestLength = 60;
    Device->Link.AnswerLength = 6;
    return STATUS_SUCCESS;
}

PUCHAR
QcwDataReserve(PQCW_DEVICE Device, PULONG Entry, PULONG64 Physical)
{
    if (!Device->SendFreeCount)
        return NULL;
    *Entry = --Device->SendFreeCount;
    return SendBuffer;
}

NTSTATUS QcwDataSend(PQCW_DEVICE Device, ULONG Entry, ULONG Length, BOOLEAN Encrypt) { ++SentFrames; SentPlain += !Encrypt; return STATUS_SUCCESS; }

VOID NTAPI
NdisMIndicateStatusEx(NDIS_HANDLE Handle, PNDIS_STATUS_INDICATION Indication)
{
    HOST_CHECK(ReportCount < 16 && KeGetCurrentIrql() == PASSIVE_LEVEL);
    Reports[ReportCount++] = Indication->StatusCode;
    if (Indication->StatusCode == NDIS_STATUS_DOT11_DISASSOCIATION)
        LastStatus = ((PDOT11_DISASSOCIATION_PARAMETERS)Indication->StatusBuffer)->uReason;
    if (Indication->StatusCode == NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION)
        LastStatus = ((PDOT11_ASSOCIATION_COMPLETION_PARAMETERS)Indication->StatusBuffer)->uStatus;
}

VOID NTAPI
NdisMSendNetBufferListsComplete(NDIS_HANDLE Handle, PNET_BUFFER_LIST Lists, ULONG Flags)
{
    for (; Lists; Lists = NET_BUFFER_LIST_NEXT_NBL(Lists), ++Completed)
        CompletedStatus = NET_BUFFER_LIST_STATUS(Lists);
}

VOID NTAPI
NdisMIndicateReceiveNetBufferLists(NDIS_HANDLE Handle, PNET_BUFFER_LIST Lists, NDIS_PORT_NUMBER Port, ULONG Count, ULONG Flags)
{
    Up = Lists;
    Indicated += Count;
}

PVOID NTAPI NdisGetDataBuffer(PNET_BUFFER Buffer, ULONG Length, PVOID Storage, ULONG Alignment, ULONG Offset) { return MmGetSystemAddressForMdlSafe(NET_BUFFER_FIRST_MDL(Buffer), 0); }
VOID NTAPI NdisFreeNetBufferList(PNET_BUFFER_LIST List) { free(NET_BUFFER_LIST_FIRST_NB(List)); free(List); }

PNET_BUFFER_LIST NTAPI
NdisAllocateNetBufferAndNetBufferList(NDIS_HANDLE Pool, USHORT Size, USHORT Fill, PMDL Mdl, ULONG Offset, SIZE_T Length)
{
    PNET_BUFFER_LIST List = calloc(1, sizeof(*List));
    PNET_BUFFER Buffer = calloc(1, sizeof(*Buffer));

    NET_BUFFER_LIST_FIRST_NB(List) = Buffer;
    NET_BUFFER_FIRST_MDL(Buffer) = Mdl;
    NET_BUFFER_DATA_LENGTH(Buffer) = (ULONG)Length;
    return List;
}

static void
Start(BOOLEAN Secure)
{
    memset(&Adapter, 0, sizeof(Adapter));
    Adapter.Device.Owner = &Adapter;
    Adapter.Device.State = QcwReady;
    Adapter.Device.SendFreeCount = 100;
    Adapter.RadioOn = Adapter.Running = TRUE;
    memcpy(Adapter.Address, "\2\1\2\3\4\5", 6);
    KeInitializeMutex(&Adapter.ConnectionMutex, 0);
    KeInitializeEvent(&Adapter.AllReturned, NotificationEvent, TRUE);
    Adapter.Settings.Ssid.uSSIDLength = 3;
    Adapter.Settings.Authentication = Secure ? DOT11_AUTH_ALGO_RSNA_PSK : DOT11_AUTH_ALGO_80211_OPEN;
    Adapter.Settings.UnicastCipher = Adapter.Settings.MulticastCipher = Secure ? DOT11_CIPHER_ALGO_CCMP : DOT11_CIPHER_ALGO_NONE;
    memcpy(TestNetwork.Bssid, "\x10\x20\x30\x40\x50\x60", 6);
    ReportCount = Joins = Leaves = Scans = SentFrames = SentPlain = Completed = Indicated = 0;
    Known = TRUE;
}

static void
Connect(BOOLEAN Secure)
{
    Start(Secure);
    HOST_CHECK(QcwConnectNetwork(&Adapter) == NDIS_STATUS_SUCCESS && Adapter.Work);
    HOST_CHECK(QcwConnectNetwork(&Adapter) == NDIS_STATUS_DOT11_MEDIA_IN_USE);
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(Joins == 1 && ReportCount == 1 && Reports[0] == NDIS_STATUS_DOT11_ASSOCIATION_START);
    Adapter.Device.Link.State = QcwLinkUp;
    QcwLinkChanged(&Adapter.Device, QcwLinkJoined, 0);
}

static void
Receive(const char *Contents, BOOLEAN Encrypted, UCHAR LastByteOfSender)
{
    UCHAR Data[64] = { 0x08, 0x42 };
    PQCW_FRAME Header = (PQCW_FRAME)Data;

    memcpy(Header->Destination, Adapter.Address, 6);
    memcpy(Header->Source, TestNetwork.Bssid, 6);
    Header->Source[5] = LastByteOfSender;
    memcpy(Header->Bssid, "\1\1\1\1\1\1", 6);
    memcpy(Data + 24, Contents, 8);
    QcwDataFrame(&Adapter.Device, Encrypted, Data, sizeof(Data));
}

static const char Handshake[] = "\xaa\xaa\x03\x00\x00\x00\x88\x8e", Internet[] = "\xaa\xaa\x03\x00\x00\x00\x08\x00";

static void
Deliver(void)
{
    KIRQL Irql;

    KeRaiseIrql(DISPATCH_LEVEL, &Irql);
    QcwMoveTraffic(&Adapter);
    KeLowerIrql(Irql);
}

static void
TestReports(void)
{
    Connect(TRUE);
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(ReportCount == 4 && Reports[1] == NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION && LastStatus == DOT11_ASSOC_STATUS_SUCCESS);
    HOST_CHECK(Reports[2] == NDIS_STATUS_LINK_STATE && Reports[3] == NDIS_STATUS_DOT11_CONNECTION_COMPLETION && Adapter.Deliver);
    QcwLinkChanged(&Adapter.Device, QcwLinkDropped, 15);
    QcwLinkChanged(&Adapter.Device, QcwLinkBroken, 0);
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(ReportCount == 6 && Reports[4] == NDIS_STATUS_DOT11_DISASSOCIATION && LastStatus == (DOT11_ASSOC_STATUS_PEER_DEAUTHENTICATED | 15));
    HOST_CHECK(Adapter.Connection == QcwConnectionNone && !Adapter.Deliver);
    HOST_CHECK(QcwDisconnectNetwork(&Adapter, DOT11_ASSOC_STATUS_DISASSOCIATED_BY_OS) == NDIS_STATUS_INVALID_STATE);

    /* The radio is off while the display is */
    Adapter.Resting = TRUE;
    HOST_CHECK(QcwConnectNetwork(&Adapter) == NDIS_STATUS_DOT11_POWER_STATE_INVALID && Adapter.Connection == QcwConnectionNone);

    /* Joined and lost before the thread looks */
    Connect(TRUE);
    QcwLinkChanged(&Adapter.Device, QcwLinkNoAnswer, 0);
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(ReportCount == 6 && Reports[4] == NDIS_STATUS_DOT11_DISASSOCIATION && LastStatus == DOT11_ASSOC_STATUS_UNREACHABLE);

    Start(TRUE);
    QcwConnectNetwork(&Adapter);
    QcwUpdateConnection(&Adapter);
    QcwLinkChanged(&Adapter.Device, QcwLinkRefused, 17);
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(ReportCount == 3 && Reports[1] == NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION && LastStatus == (DOT11_ASSOC_STATUS_ASSOCIATION_RESPONSE | 17) &&
               Reports[2] == NDIS_STATUS_DOT11_CONNECTION_COMPLETION);

    Connect(TRUE);
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(QcwDisconnectNetwork(&Adapter, DOT11_ASSOC_STATUS_DISASSOCIATED_BY_OS) == NDIS_STATUS_SUCCESS);
    HOST_CHECK(Leaves == 1 && ReportCount == 6 && LastStatus == DOT11_ASSOC_STATUS_DISASSOCIATED_BY_OS);

    /* The next connection waits until the last one has ended in the radio */
    HOST_CHECK(QcwConnectNetwork(&Adapter) == NDIS_STATUS_SUCCESS);
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(Joins == 1 && Adapter.Connection == QcwConnectionWanted);
    Adapter.Device.Link.State = QcwLinkIdle;
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(Joins == 2 && Adapter.Connection == QcwConnectionJoining);
}

static void
TestUnknownNetwork(void)
{
    Start(TRUE);
    Known = FALSE;
    QcwConnectNetwork(&Adapter);
    QcwUpdateConnection(&Adapter);
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(Scans == 1 && !ReportCount && Adapter.Connection == QcwConnectionWanted);
    Adapter.Device.Scanning = FALSE;
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(Scans == 1 && ReportCount == 2 && LastStatus == DOT11_ASSOC_STATUS_UNREACHABLE && Adapter.Connection == QcwConnectionNone);

    Start(TRUE);
    Adapter.Settings.MulticastCipher = DOT11_CIPHER_ALGO_NONE;
    HOST_CHECK(QcwConnectNetwork(&Adapter) == NDIS_STATUS_INVALID_STATE);

    /* The radio never becomes ready */
    Start(TRUE);
    Adapter.Device.State = QcwFailed;
    QcwConnectNetwork(&Adapter);
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(!ReportCount);
    HostSetInterruptTime(HostGetInterruptTime() + QCW_CONNECT_TIME + 1);
    QcwUpdateConnection(&Adapter);
    HOST_CHECK(ReportCount == 2 && Adapter.Connection == QcwConnectionNone);
}

static void
TestReceive(void)
{
    ULONG Allocations = HostPoolAllocations - HostPoolFrees;
    const UCHAR *Frame;

    Connect(TRUE);
    /* Held until the system knows about the link */
    Receive(Handshake, FALSE, 0x60);
    Deliver();
    HOST_CHECK(!Indicated && Adapter.HeldCount == 1);
    QcwUpdateConnection(&Adapter);
    Deliver();
    HOST_CHECK(Indicated == 1 && Adapter.ReturnCount == 1 && !KeReadStateEvent(&Adapter.AllReturned));
    Frame = MmGetSystemAddressForMdlSafe(NET_BUFFER_FIRST_MDL(NET_BUFFER_LIST_FIRST_NB(Up)), 0);
    HOST_CHECK(Frame[1] == 0x02 && !memcmp(Frame + 24, Handshake, 8));
    QcwReturn(&Adapter, Up, 0);
    HOST_CHECK(!Adapter.ReturnCount && KeReadStateEvent(&Adapter.AllReturned));

    /* Without encryption, from another station, from this station */
    Receive(Internet, FALSE, 0x60);
    Receive(Internet, TRUE, 0x61);
    HOST_CHECK(!Adapter.HeldCount);
    memcpy(Adapter.Address, "\1\1\1\1\1\1", 6);
    Receive(Internet, TRUE, 0x60);
    HOST_CHECK(!Adapter.HeldCount);
    memcpy(Adapter.Address, "\2\1\2\3\4\5", 6);
    Receive(Internet, TRUE, 0x60);
    HOST_CHECK(Adapter.HeldCount == 1);
    QcwPause(&Adapter, NULL);
    HOST_CHECK(!Adapter.HeldCount && Indicated == 1);
    Receive(Internet, TRUE, 0x60);
    HOST_CHECK(!Adapter.HeldCount);
    HOST_CHECK(HostPoolAllocations - HostPoolFrees == Allocations);
}

static PNET_BUFFER_LIST
MakeSend(const char *Contents)
{
    static UCHAR Data[8][64];
    static ULONG Next;
    PUCHAR Frame = Data[Next++ % 8];

    memcpy(Frame + 24, Contents, 8);
    return NdisAllocateNetBufferAndNetBufferList(NULL, 0, 0, IoAllocateMdl(Frame, 64, FALSE, FALSE, NULL), 0, 64);
}

static void
TestSend(void)
{
    DOT11_EXTSTA_SEND_CONTEXT Plain = { { 0 } };
    PNET_BUFFER_LIST List;
    UCHAR Id;

    Connect(TRUE);
    QcwSend(&Adapter, MakeSend(Handshake), 0, 0);
    HOST_CHECK(!SentFrames && CompletedStatus == NDIS_STATUS_MEDIA_DISCONNECTED);
    QcwUpdateConnection(&Adapter);
    QcwSend(&Adapter, MakeSend(Handshake), 0, 0);
    HOST_CHECK(SentFrames == 1 && SentPlain == 1 && Completed == 2 && CompletedStatus == NDIS_STATUS_SUCCESS);
    /* Nothing else goes out without a key */
    QcwSend(&Adapter, MakeSend(Internet), 0, 0);
    HOST_CHECK(SentFrames == 1 && Completed == 3 && CompletedStatus == NDIS_STATUS_FAILURE);

    Adapter.Device.Link.Encrypted = TRUE;
    QcwSend(&Adapter, MakeSend(Internet), 0, 0);
    HOST_CHECK(SentFrames == 2 && SentPlain == 1);
    Plain.usExemptionActionType = DOT11_EXEMPT_ALWAYS;
    List = MakeSend(Handshake);
    NET_BUFFER_LIST_INFO(List, MediaSpecificInformation) = &Plain;
    QcwSend(&Adapter, List, 0, 0);
    HOST_CHECK(SentFrames == 3 && SentPlain == 2);
    List = MakeSend(Internet);
    NET_BUFFER_LIST_INFO(List, MediaSpecificInformation) = &Plain;
    QcwSend(&Adapter, List, 0, 0);
    HOST_CHECK(SentFrames == 3);

    /* Too many frames wait, in order, and can be cancelled */
    Completed = 0;
    Adapter.Device.SendFreeCount = QCW_SPARE_BUFFERS;
    QcwSend(&Adapter, MakeSend(Internet), 0, 0);
    List = MakeSend(Internet);
    NDIS_SET_NET_BUFFER_LIST_CANCEL_ID(List, &Id);
    QcwSend(&Adapter, List, 0, 0);
    HOST_CHECK(!Completed && SentFrames == 3);
    QcwCancelSend(&Adapter, &Id);
    HOST_CHECK(Completed == 1 && CompletedStatus == NDIS_STATUS_SEND_ABORTED);
    Adapter.Device.SendFreeCount = 100;
    Deliver();
    HOST_CHECK(Completed == 2 && SentFrames == 4 && !Adapter.FirstWaiting);

    Adapter.Device.SendFreeCount = 0;
    QcwSend(&Adapter, MakeSend(Internet), 0, 0);
    QcwDisconnectNetwork(&Adapter, DOT11_ASSOC_STATUS_DISASSOCIATED_BY_OS);
    HOST_CHECK(Completed == 3 && CompletedStatus == NDIS_STATUS_MEDIA_DISCONNECTED);
    QcwPause(&Adapter, NULL);
    QcwSend(&Adapter, MakeSend(Internet), 0, 0);
    HOST_CHECK(CompletedStatus == NDIS_STATUS_PAUSED);
}

static void
TestKeys(void)
{
    UCHAR Data[FIELD_OFFSET(DOT11_KEY_ALGO_CCMP, ucCCMPKey) + QCW_KEY_LENGTH] = { 0 };
    PDOT11_KEY_ALGO_CCMP Key = (PDOT11_KEY_ALGO_CCMP)Data;

    Connect(TRUE);
    HOST_CHECK(QcwInstallKey(&Adapter, FALSE, 0, Data, sizeof(Data)) == NDIS_STATUS_INVALID_DATA);
    Key->ulCCMPKeyLength = QCW_KEY_LENGTH;
    HOST_CHECK(QcwInstallKey(&Adapter, FALSE, 0, Data, sizeof(Data) - 1) == NDIS_STATUS_INVALID_DATA);
    HOST_CHECK(QcwInstallKey(&Adapter, FALSE, 0, Data, sizeof(Data)) == NDIS_STATUS_SUCCESS);
}

int
main(void)
{
    HostSetInterruptTime(QCW_SECOND);
    TestReports();
    TestUnknownNetwork();
    TestReceive();
    TestSend();
    TestKeys();
    return HOST_CHECK_DONE();
}
