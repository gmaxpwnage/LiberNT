/*
 * PROJECT:     LiberNT Qualcomm Cellular Network Adapter Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Stands in for the Ethernet that the cellular network does not have
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define QCN_ADDRESS_LENGTH          6
#define QCN_HEADER_LENGTH           14
#define QCN_REPLY_MAXIMUM           400
#define QCN_KIND_IPV4               0x0800
#define QCN_KIND_ARP                0x0806

/* What the network has given. All addresses are in the order of the network. */
typedef struct _QCN_LEASE
{
    UCHAR Station[QCN_ADDRESS_LENGTH];
    UCHAR Router[QCN_ADDRESS_LENGTH];
    UCHAR Address[4];
    UCHAR Gateway[4];
    UCHAR NameServers[2][4];
    UCHAR PrefixLength;
    USHORT PacketMaximum;
} QCN_LEASE, *PQCN_LEASE;

typedef enum _QCN_ACTION
{
    QcnDrop,
    QcnForward,                         /* The packet behind the header goes to the network */
    QcnReply                            /* Another frame goes back to the system */
} QCN_ACTION;

QCN_ACTION
QcnHandleFrame(
    _In_ const QCN_LEASE *Lease,
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length,
    _Out_writes_bytes_(QCN_REPLY_MAXIMUM) PUCHAR Reply,
    _Out_ PULONG ReplyLength);

/* The header in front of a packet from the network */
VOID
QcnWriteHeader(
    _In_ const QCN_LEASE *Lease,
    _Out_writes_bytes_(QCN_HEADER_LENGTH) PUCHAR Frame);
