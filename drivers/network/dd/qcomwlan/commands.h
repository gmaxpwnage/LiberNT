/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Builds commands and takes events apart
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* Kinds of blocks. Each block starts with its length and its kind. */
#define QCW_BLOCK_WORDS             16
#define QCW_BLOCK_BYTES             17
#define QCW_BLOCK_LIST              18
#define QCW_BLOCK_FIXED_LIST        19
#define QCW_BLOCK_CHANNEL           80

#define QCW_MODE_11A                0
#define QCW_MODE_11G                1
#define QCW_MODE_11A_HT20           4
#define QCW_MODE_11G_HT20           5
#define QCW_MODE_11A_HT40           6
#define QCW_MODE_VHT20              8
#define QCW_MODE_VHT40              9
#define QCW_MODE_VHT80              10
#define QCW_CHANNEL_PASSIVE         0x0080
#define QCW_CHANNEL_RADAR           0x0400
#define QCW_CHANNEL_ALLOW_HT        0x0800
#define QCW_CHANNEL_ALLOW_VHT       0x1000

typedef struct _QCW_BLOCK
{
    USHORT Length;
    USHORT Kind;
} QCW_BLOCK, *PQCW_BLOCK;

typedef struct _QCW_CHANNEL
{
    ULONG Frequency;
    ULONG Center;
    ULONG SecondCenter;
    ULONG Flags;
    UCHAR MinimumPower;
    UCHAR MaximumPower;
    UCHAR RegulatoryPower;
    UCHAR RegulatoryClass;
    UCHAR AntennaGain;
    UCHAR MaximumSendPower;
    USHORT Reserved;
} QCW_CHANNEL, *PQCW_CHANNEL;
C_ASSERT(sizeof(QCW_CHANNEL) == 24);

#define QCW_CHANNEL_BLOCK_SIZE      (sizeof(QCW_BLOCK) + sizeof(QCW_CHANNEL))

/* Capacity is the size of all blocks with their headers */
PQCW_COMMAND
QcwCommandCreate(
    _In_ ULONG Id,
    _In_ ULONG Capacity);

/* Returns the contents of the new block, all zero. A list contains the blocks that are added after it. */
PVOID
QcwCommandAdd(
    _Inout_ PQCW_COMMAND Command,
    _In_ USHORT Kind,
    _In_ ULONG Length,
    _In_ BOOLEAN List);

/* Center differs from the frequency for a wide channel */
VOID
QcwCommandAddChannel(
    _Inout_ PQCW_COMMAND Command,
    _In_ ULONG Frequency,
    _In_ ULONG Center,
    _In_ ULONG Flags);

VOID
QcwCommandSend(
    _Inout_ PQCW_DEVICE Device,
    _In_ PQCW_COMMAND Command);

/* Finds block number Index of a kind */
const VOID *
QcwFindBlock(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ USHORT Kind,
    _In_ ULONG Index,
    _In_ ULONG Minimum,
    _Out_opt_ PULONG Size);

/* The limits of a channel. Returns FALSE if it is not to be used. */
BOOLEAN
QcwFindChannel(
    _In_ ULONG Frequency,
    _Out_ PULONG Flags);
