/*
 * PROJECT:     LiberNT WinRT cryptography
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Forms in which a program gets an RSA public key
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <bcrypt.h>
#include "publickey.h"

#define DER_INTEGER                 0x02
#define DER_BIT_STRING              0x03
#define DER_SEQUENCE                0x30

/* Writes from the end to the front, because every header holds the length of what follows */
typedef struct _DER
{
    UCHAR Data[PUBLIC_KEY_LIMIT];
    ULONG Start;
} DER, *PDER;

static
VOID
Put(
    _Inout_ PDER Der,
    _In_reads_(Size) const UCHAR *Data,
    _In_ ULONG Size)
{
    Der->Start -= Size;
    CopyMemory(Der->Data + Der->Start, Data, Size);
}

static
VOID
PutByte(
    _Inout_ PDER Der,
    _In_ UCHAR Value)
{
    Put(Der, &Value, 1);
}

static
VOID
PutHeader(
    _Inout_ PDER Der,
    _In_ UCHAR Tag,
    _In_ ULONG End)
{
    ULONG Length = End - Der->Start;

    PutByte(Der, (UCHAR)Length);
    if (Length > 0xFF)
        PutByte(Der, (UCHAR)(Length >> 8));
    if (Length > 0x7F)
        PutByte(Der, Length > 0xFF ? 0x82 : 0x81);
    PutByte(Der, Tag);
}

static
VOID
PutInteger(
    _Inout_ PDER Der,
    _In_reads_(Size) const UCHAR *Data,
    _In_ ULONG Size)
{
    ULONG End = Der->Start;

    Put(Der, Data, Size);
    if (Data[0] & 0x80)
        PutByte(Der, 0);
    PutHeader(Der, DER_INTEGER, End);
}

static
ULONG
EncodeDer(
    _In_ BOOLEAN Info,
    _In_ const UCHAR *Modulus,
    _In_ const UCHAR *Exponent,
    _Out_ PUCHAR Blob)
{
    /* rsaEncryption without parameters */
    static const UCHAR Algorithm[] = { 0x30, 0x0D, 0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01, 0x05, 0x00 };
    DER Der = { .Start = PUBLIC_KEY_LIMIT };

    PutInteger(&Der, Exponent, PUBLIC_KEY_EXPONENT_SIZE);
    PutInteger(&Der, Modulus, PUBLIC_KEY_MODULUS_SIZE);
    PutHeader(&Der, DER_SEQUENCE, PUBLIC_KEY_LIMIT);
    if (Info)
    {
        PutByte(&Der, 0);
        PutHeader(&Der, DER_BIT_STRING, PUBLIC_KEY_LIMIT);
        Put(&Der, Algorithm, sizeof(Algorithm));
        PutHeader(&Der, DER_SEQUENCE, PUBLIC_KEY_LIMIT);
    }
    CopyMemory(Blob, Der.Data + Der.Start, PUBLIC_KEY_LIMIT - Der.Start);
    return PUBLIC_KEY_LIMIT - Der.Start;
}

ULONG
EncodePublicKey(
    _In_ ULONG Form,
    _In_reads_(PUBLIC_KEY_MODULUS_SIZE) const UCHAR *Modulus,
    _In_reads_(PUBLIC_KEY_EXPONENT_SIZE) const UCHAR *Exponent,
    _Out_writes_(PUBLIC_KEY_LIMIT) PUCHAR Blob)
{
    BCRYPT_RSAKEY_BLOB Next = { BCRYPT_RSAPUBLIC_MAGIC, PUBLIC_KEY_MODULUS_SIZE * 8, PUBLIC_KEY_EXPONENT_SIZE, PUBLIC_KEY_MODULUS_SIZE };
    struct
    {
        BLOBHEADER Header;
        RSAPUBKEY Key;
    } Legacy = { { PUBLICKEYBLOB, CUR_BLOB_VERSION, 0, CALG_RSA_KEYX }, { BCRYPT_RSAPUBLIC_MAGIC, PUBLIC_KEY_MODULUS_SIZE * 8, 0 } };
    ULONG Index;

    switch (Form)
    {
        case PUBLIC_KEY_X509:
        case PUBLIC_KEY_PKCS1:
            return EncodeDer(Form == PUBLIC_KEY_X509, Modulus, Exponent, Blob);

        case PUBLIC_KEY_BCRYPT:
            CopyMemory(Blob, &Next, sizeof(Next));
            CopyMemory(Blob + sizeof(Next), Exponent, PUBLIC_KEY_EXPONENT_SIZE);
            CopyMemory(Blob + sizeof(Next) + PUBLIC_KEY_EXPONENT_SIZE, Modulus, PUBLIC_KEY_MODULUS_SIZE);
            return sizeof(Next) + PUBLIC_KEY_EXPONENT_SIZE + PUBLIC_KEY_MODULUS_SIZE;

        case PUBLIC_KEY_CAPI1:
            for (Index = 0; Index < PUBLIC_KEY_EXPONENT_SIZE; ++Index)
                Legacy.Key.pubexp = Legacy.Key.pubexp << 8 | Exponent[Index];
            CopyMemory(Blob, &Legacy, sizeof(Legacy));
            for (Index = 0; Index < PUBLIC_KEY_MODULUS_SIZE; ++Index)
                Blob[sizeof(Legacy) + Index] = Modulus[PUBLIC_KEY_MODULUS_SIZE - 1 - Index];
            return sizeof(Legacy) + PUBLIC_KEY_MODULUS_SIZE;
    }
    return 0;
}
