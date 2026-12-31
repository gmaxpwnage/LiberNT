/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The file that says which fingers may sign in
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <string.h>
#include <hostcheck.h>
#include "base/services/wbiosrvc/store.c"

static WBIO_OWNER Owner(UCHAR Number, ULONG Size)
{
    WBIO_OWNER New = { Size };

    memset(New.Sid, Number, Size);
    return New;
}

static void Add(PWBIO_STORE Store, UCHAR Mark, UCHAR Finger, BOOLEAN Trusted, WBIO_OWNER One)
{
    WBIO_RECORD Record = { Finger, Trusted, TRUE };

    Record.Owner = One;
    memset(Record.Mark, Mark, sizeof(Record.Mark));
    Store->Records[Store->Count++] = Record;
}

static void TestFile(void)
{
    static WBIO_STORE Store, Read, Empty;
    static UCHAR File[STORE_FILE_LIMIT], Broken[STORE_FILE_LIMIT + 1];
    ULONG Size, Index, Accepted = 0;

    Size = StoreFormat(&Store, File);
    HOST_CHECK(Size == 16);
    HOST_CHECK(StoreParse(File, Size, &Read) && !Read.Count);

    for (Index = 0; Index < STORE_LIMIT; ++Index)
        Add(&Store, (UCHAR)Index, (UCHAR)(0xF5 + Index % 10), TRUE, Owner((UCHAR)Index, Index ? 28 : STORE_SID_SIZE));
    HOST_CHECK(StoreFormat(&Store, File) == STORE_FILE_LIMIT);
    HOST_CHECK(StoreParse(File, STORE_FILE_LIMIT, &Read));
    HOST_CHECK(!memcmp(&Read, &Store, sizeof(Store)));

    Store.Records[0].Trusted = FALSE;
    Store.Records[2].Marked = FALSE;
    for (Index = 6; Index < STORE_LIMIT; ++Index)
        Store.Records[Index].Trusted = FALSE;
    Size = StoreFormat(&Store, File);
    HOST_CHECK(Size == 16 + 4 * 108);
    HOST_CHECK(StoreParse(File, Size, &Read) && Read.Count == 4 && !memcmp(&Read.Records[1], &Store.Records[3], sizeof(WBIO_RECORD)));

    for (Index = 0; Index < Size; ++Index)
    {
        memcpy(Broken, File, Size);
        Broken[Index] ^= 0x10;
        Accepted += StoreParse(Broken, Size, &Read);
        HOST_CHECK(!memcmp(&Read, &Empty, sizeof(Empty)));
    }
    HOST_CHECK(!Accepted);
    for (Index = 0; Index < Size; ++Index)
        Accepted += StoreParse(File, Index, &Read);
    HOST_CHECK(!Accepted);
    memcpy(Broken, File, Size);
    Broken[Size] = 0;
    HOST_CHECK(!StoreParse(Broken, Size + 1, &Read));

    Store.Records[1].Owner.Size = 4;
    HOST_CHECK(!StoreParse(File, StoreFormat(&Store, File), &Read));
}

static void TestFind(void)
{
    WBIO_OWNER One = Owner(1, 28), Two = Owner(2, 28), Longer = Owner(1, 32), None = { 0 };
    static WBIO_STORE Store, Known;
    UCHAR Mark[STORE_MARK_SIZE];

    Add(&Store, 7, 0xF5, FALSE, One);
    Add(&Store, 8, 0xF6, TRUE, One);
    Add(&Store, 9, 0xF5, TRUE, Two);
    memset(Mark, 9, sizeof(Mark));
    HOST_CHECK(StoreFindMark(&Store, &Two, Mark) == &Store.Records[2]);
    HOST_CHECK(!StoreFindMark(&Store, &One, Mark));
    Store.Records[2].Marked = FALSE;
    HOST_CHECK(!StoreFindMark(&Store, &Two, Mark));
    Store.Records[2].Marked = TRUE;
    HOST_CHECK(StoreFindFinger(&Store, &Two, 0xF5) == &Store.Records[2]);
    HOST_CHECK(StoreFindFinger(&Store, &One, 0xFF) == &Store.Records[0]);
    HOST_CHECK(!StoreFindFinger(&Store, &Two, 0xF6));
    HOST_CHECK(!StoreFindFinger(&Store, &Longer, 0xFF));
    HOST_CHECK(!StoreSameOwner(&None, &None));

    Add(&Known, 7, 0xF5, TRUE, One);
    Add(&Known, 8, 0xF5, TRUE, One);
    Add(&Known, 9, 0xF5, FALSE, Two);
    StoreTakeTrust(&Store, &Known);
    HOST_CHECK(Store.Records[0].Trusted && !Store.Records[1].Trusted && !Store.Records[2].Trusted);
}

int main(void)
{
    TestFile();
    TestFind();
    return HOST_CHECK_DONE();
}
