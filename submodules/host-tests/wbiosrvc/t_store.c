/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The file that says which finger belongs to which account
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

static void Add(PWBIO_STORE Store, ULONG Template, UCHAR Finger, BOOLEAN Trusted, WBIO_OWNER One)
{
    WBIO_RECORD Record = { Template, Finger, Trusted, One };

    Store->Records[Store->Count++] = Record;
}

static void TestFile(void)
{
    WBIO_STORE Store, Read, Empty;
    UCHAR File[STORE_FILE_LIMIT], Broken[STORE_FILE_LIMIT + 1];
    ULONG Size, Index, Accepted = 0;

    memset(&Store, 0, sizeof(Store));
    memset(&Empty, 0, sizeof(Empty));
    Size = StoreFormat(&Store, File);
    HOST_CHECK(Size == 16);
    HOST_CHECK(StoreParse(File, Size, &Read) && !Read.Count);

    for (Index = 0; Index < STORE_LIMIT; ++Index)
        Add(&Store, 0x11223344 + Index, (UCHAR)(0xF5 + Index % 10), Index & 1, Owner((UCHAR)Index, Index ? 28 : STORE_SID_SIZE));
    Size = StoreFormat(&Store, File);
    HOST_CHECK(Size == STORE_FILE_LIMIT);
    HOST_CHECK(StoreParse(File, Size, &Read));
    HOST_CHECK(!memcmp(&Read, &Store, sizeof(Store)));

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

    Store.Count = 1;
    Store.Records[0].Template = 0;
    HOST_CHECK(!StoreParse(File, StoreFormat(&Store, File), &Read));
}

static void TestFind(void)
{
    WBIO_OWNER One = Owner(1, 28), Two = Owner(2, 28), Longer = Owner(1, 32), None = { 0 };
    WBIO_STORE Store = { 0 };

    Add(&Store, 7, 0xF5, FALSE, One);
    Add(&Store, 8, 0xF6, TRUE, One);
    Add(&Store, 9, 0xF5, TRUE, Two);
    HOST_CHECK(StoreFindTemplate(&Store, 9) == &Store.Records[2]);
    HOST_CHECK(!StoreFindTemplate(&Store, 0));
    HOST_CHECK(!StoreFindTemplate(&Store, 10));
    HOST_CHECK(StoreFindFinger(&Store, &Two, 0xF5) == &Store.Records[2]);
    HOST_CHECK(StoreFindFinger(&Store, &One, 0xFF) == &Store.Records[0]);
    HOST_CHECK(!StoreFindFinger(&Store, &Two, 0xF6));
    HOST_CHECK(!StoreFindFinger(&Store, &Longer, 0xFF));
    HOST_CHECK(!StoreSameOwner(&None, &None));
    StoreRemove(&Store, &Store.Records[0]);
    HOST_CHECK(Store.Count == 2 && Store.Records[0].Template == 8 && Store.Records[1].Template == 9 && !Store.Records[2].Template);
    StoreRemove(&Store, &Store.Records[1]);
    HOST_CHECK(Store.Count == 1 && Store.Records[0].Template == 8 && !Store.Records[1].Template);
}

int main(void)
{
    TestFile();
    TestFind();
    return HOST_CHECK_DONE();
}
