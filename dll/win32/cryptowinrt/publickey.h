/*
 * PROJECT:     LiberNT WinRT cryptography
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Forms in which a program gets an RSA public key
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define PUBLIC_KEY_MODULUS_SIZE     256
#define PUBLIC_KEY_EXPONENT_SIZE    3
#define PUBLIC_KEY_LIMIT            320

/* The values of CryptographicPublicKeyBlobType */
enum public_key_form
{
    PUBLIC_KEY_X509 = 0,
    PUBLIC_KEY_PKCS1 = 1,
    PUBLIC_KEY_BCRYPT = 2,
    PUBLIC_KEY_CAPI1 = 3,
};

/* Both numbers are big endian and have no leading zero. Returns the size or 0 for an unknown form. */
ULONG
EncodePublicKey(
    _In_ ULONG Form,
    _In_reads_(PUBLIC_KEY_MODULUS_SIZE) const UCHAR *Modulus,
    _In_reads_(PUBLIC_KEY_EXPONENT_SIZE) const UCHAR *Exponent,
    _Out_writes_(PUBLIC_KEY_LIMIT) PUCHAR Blob);
