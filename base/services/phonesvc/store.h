/*
 * PROJECT:     LiberNT Phone Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Messages and ended calls that no program has taken yet
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define STORE_PART_COUNT            64
/* A message whose other parts do not come is given up after this time */
#define STORE_PART_MILLISECONDS     300000

/* A part of a long message, as it came */
typedef struct _STORE_PART
{
    UCHAR Length;                       /* 0 = not used */
    UCHAR Pdu[PDU_MAXIMUM];
    ULONG Since;
    PDU_MESSAGE Message;
} STORE_PART, *PSTORE_PART;

typedef struct _STORE
{
    HISTORY Items;
    ULONG FirstNumber;                  /* Of the first item. They count up. */
    PCWSTR MissingPart;
    STORE_PART Parts[STORE_PART_COUNT];
} STORE, *PSTORE;

VOID
StoreInitialize(
    _Out_ PSTORE Store,
    _In_z_ PCWSTR MissingPart);

VOID
StoreFree(
    _Inout_ PSTORE Store);

/* Returns FALSE if the message cannot be read */
BOOLEAN
StoreAddMessage(
    _Inout_ PSTORE Store,
    _In_reads_bytes_(Length) const UCHAR *Pdu,
    _In_ ULONG Length,
    _In_ ULONG Ticks);

/* Gives up messages that are not complete in time. Returns TRUE if there was one. */
BOOLEAN
StoreExpire(
    _Inout_ PSTORE Store,
    _In_ ULONG Ticks);

/* The first item behind the one with the number After, NULL if there is none */
const HISTORY_ENTRY *
StoreFind(
    _In_ const STORE *Store,
    _In_ ULONG After,
    _Out_ PULONG Number);

/* Removes the items up to this one. Returns TRUE if there were any. */
BOOLEAN
StoreRemove(
    _Inout_ PSTORE Store,
    _In_ ULONG Number);

/* The text of a file with everything in it. The caller frees it. */
PWSTR
StoreFormat(
    _In_ const STORE *Store);

VOID
StoreRead(
    _Inout_ PSTORE Store,
    _In_z_ PCWSTR Content,
    _In_ ULONG Ticks);
