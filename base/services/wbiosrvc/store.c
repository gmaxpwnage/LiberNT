/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Fingers of the accounts, and which of them may sign in
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include "store.h"

#define STORE_MAGIC                 0x42574E4C
#define STORE_VERSION               2
#define HEADER_SIZE                 16
#define RECORD_SIZE                 108
#define MARK_OFFSET                 8
#define SID_OFFSET                  (MARK_OFFSET + STORE_MARK_SIZE)
#define SID_MINIMUM                 8

static
VOID
PutNumber(
    _Out_writes_bytes_(4) PUCHAR Place,
    _In_ ULONG Number)
{
    ULONG Index;

    for (Index = 0; Index < 4; ++Index)
        Place[Index] = (UCHAR)(Number >> (8 * Index));
}

static
ULONG
GetNumber(
    _In_reads_bytes_(4) const UCHAR *Place)
{
    return Place[0] | (ULONG)Place[1] << 8 | (ULONG)Place[2] << 16 | (ULONG)Place[3] << 24;
}

static
ULONG
Checksum(
    _In_reads_bytes_(Size) const UCHAR *Data,
    _In_ ULONG Size)
{
    ULONG Value = 0xFFFFFFFF, Index, Bit;

    for (Index = 0; Index < Size; ++Index)
    {
        Value ^= Data[Index];
        for (Bit = 0; Bit < 8; ++Bit)
            Value = Value >> 1 ^ (Value & 1 ? 0xEDB88320 : 0);
    }
    return ~Value;
}

BOOLEAN
StoreParse(
    _In_reads_bytes_(Size) const UCHAR *File,
    _In_ ULONG Size,
    _Out_ PWBIO_STORE Store)
{
    const UCHAR *Place = File + HEADER_SIZE;
    ULONG Count, Index;

    ZeroMemory(Store, sizeof(*Store));
    if (Size < HEADER_SIZE || GetNumber(File) != STORE_MAGIC || GetNumber(File + 4) != STORE_VERSION)
        return FALSE;
    Count = GetNumber(File + 8);
    if (Count > STORE_LIMIT || Size != HEADER_SIZE + Count * RECORD_SIZE ||
        GetNumber(File + 12) != Checksum(Place, Count * RECORD_SIZE))
        return FALSE;
    for (Index = 0; Index < Count; ++Index, Place += RECORD_SIZE)
    {
        PWBIO_RECORD Record = &Store->Records[Index];

        Record->Finger = Place[0];
        Record->Trusted = Record->Marked = TRUE;
        Record->Owner.Size = GetNumber(Place + 4);
        if (Record->Owner.Size < SID_MINIMUM || Record->Owner.Size > STORE_SID_SIZE)
        {
            ZeroMemory(Store, sizeof(*Store));
            return FALSE;
        }
        CopyMemory(Record->Mark, Place + MARK_OFFSET, STORE_MARK_SIZE);
        CopyMemory(Record->Owner.Sid, Place + SID_OFFSET, Record->Owner.Size);
    }
    Store->Count = Count;
    return TRUE;
}

ULONG
StoreFormat(
    _In_ const WBIO_STORE *Store,
    _Out_writes_bytes_(STORE_FILE_LIMIT) PUCHAR File)
{
    PUCHAR Place = File + HEADER_SIZE;
    ULONG Count = 0, Index;

    ZeroMemory(File, STORE_FILE_LIMIT);
    for (Index = 0; Index < Store->Count; ++Index)
    {
        const WBIO_RECORD *Record = &Store->Records[Index];

        if (!Record->Trusted || !Record->Marked)
            continue;
        Place[0] = Record->Finger;
        PutNumber(Place + 4, Record->Owner.Size);
        CopyMemory(Place + MARK_OFFSET, Record->Mark, STORE_MARK_SIZE);
        CopyMemory(Place + SID_OFFSET, Record->Owner.Sid, Record->Owner.Size);
        Place += RECORD_SIZE;
        ++Count;
    }
    PutNumber(File, STORE_MAGIC);
    PutNumber(File + 4, STORE_VERSION);
    PutNumber(File + 8, Count);
    PutNumber(File + 12, Checksum(File + HEADER_SIZE, Count * RECORD_SIZE));
    return HEADER_SIZE + Count * RECORD_SIZE;
}

BOOLEAN
StoreSameOwner(
    _In_ const WBIO_OWNER *One,
    _In_ const WBIO_OWNER *Other)
{
    return One->Size && One->Size == Other->Size && One->Size <= STORE_SID_SIZE && !memcmp(One->Sid, Other->Sid, One->Size);
}

PWBIO_RECORD
StoreFindMark(
    _In_ PWBIO_STORE Store,
    _In_ const WBIO_OWNER *Owner,
    _In_reads_bytes_(STORE_MARK_SIZE) const UCHAR *Mark)
{
    ULONG Index;

    for (Index = 0; Index < Store->Count; ++Index)
    {
        if (Store->Records[Index].Marked && StoreSameOwner(&Store->Records[Index].Owner, Owner) &&
            !memcmp(Store->Records[Index].Mark, Mark, STORE_MARK_SIZE))
            return &Store->Records[Index];
    }
    return NULL;
}

PWBIO_RECORD
StoreFindFinger(
    _In_ PWBIO_STORE Store,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger)
{
    ULONG Index;

    for (Index = 0; Index < Store->Count; ++Index)
    {
        if (StoreSameOwner(&Store->Records[Index].Owner, Owner) && (Finger == 0xFF || Store->Records[Index].Finger == Finger))
            return &Store->Records[Index];
    }
    return NULL;
}

VOID
StoreTakeTrust(
    _Inout_ PWBIO_STORE Store,
    _In_ PWBIO_STORE From)
{
    PWBIO_RECORD Record, Known;
    ULONG Index;

    for (Index = 0; Index < Store->Count; ++Index)
    {
        Record = &Store->Records[Index];
        Known = Record->Marked ? StoreFindMark(From, &Record->Owner, Record->Mark) : NULL;
        Record->Trusted = Known && Known->Trusted && Known->Finger == Record->Finger;
    }
}
