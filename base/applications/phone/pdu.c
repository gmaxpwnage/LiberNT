/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Text messages as the cellular network carries them (3GPP TS 23.040 and 23.038)
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <libernt/debug.h>
#include "pdu.h"

#define PDU_KIND_MASK               0x03
#define PDU_KIND_DELIVER            0x00
#define PDU_KIND_SUBMIT             0x01
#define PDU_HAS_HEADER              0x40
#define PDU_NUMBER_NATIONAL         0x81
#define PDU_NUMBER_INTERNATIONAL    0x91
#define PDU_NUMBER_TYPE             0x70
#define PDU_NUMBER_TYPE_FOREIGN     0x10
#define PDU_NUMBER_TYPE_TEXT        0x50
#define PDU_CODING_WIDE             0x08
#define PDU_USER_BYTES              140
#define PDU_USER_SEPTETS            160
#define PDU_JOIN_SIZE               6           /* Length, kind, length, reference, count, part */
#define PDU_JOIN_SEPTETS            7           /* The same, filled up to a whole septet */
#define PDU_ESCAPE                  0x1b

/* The default alphabet. Its letters beyond ASCII are written by their number. */
static const WCHAR PduAlphabet[128] =
{
    '@', 0xa3, '$', 0xa5, 0xe8, 0xe9, 0xf9, 0xec, 0xf2, 0xc7, '\n', 0xd8, 0xf8, '\r', 0xc5, 0xe5,
    0x394, '_', 0x3a6, 0x393, 0x39b, 0x3a9, 0x3a0, 0x3a8, 0x3a3, 0x398, 0x39e, 0xffff, 0xc6, 0xe6, 0xdf, 0xc9,
    ' ', '!', '"', '#', 0xa4, '%', '&', '\'', '(', ')', '*', '+', ',', '-', '.', '/',
    '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', ':', ';', '<', '=', '>', '?',
    0xa1, 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O',
    'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z', 0xc4, 0xd6, 0xd1, 0xdc, 0xa7,
    0xbf, 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o',
    'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z', 0xe4, 0xf6, 0xf1, 0xfc, 0xe0
};

/* These follow an escape */
static const struct
{
    UCHAR Code;
    WCHAR Letter;
} PduExtension[] =
{
    { 0x0a, '\f' }, { 0x14, '^' }, { 0x28, '{' }, { 0x29, '}' }, { 0x2f, '\\' }, { 0x3c, '[' },
    { 0x3d, '~' }, { 0x3e, ']' }, { 0x40, '|' }, { 0x65, 0x20ac }
};

/* Returns how many septets the letter takes, 0 if the alphabet does not have it */
static
ULONG
PduFindLetter(
    _In_ WCHAR Letter,
    _Out_writes_(2) PUCHAR Septets)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(PduAlphabet); ++Index)
    {
        if (PduAlphabet[Index] == Letter && Index != PDU_ESCAPE)
        {
            Septets[0] = (UCHAR)Index;
            return 1;
        }
    }
    for (Index = 0; Index < RTL_NUMBER_OF(PduExtension); ++Index)
    {
        if (PduExtension[Index].Letter == Letter)
        {
            Septets[0] = PDU_ESCAPE;
            Septets[1] = PduExtension[Index].Code;
            return 2;
        }
    }
    return 0;
}

static
BOOLEAN
PduNeedsWide(
    _In_z_ const WCHAR *Text)
{
    UCHAR Septets[2];

    for (; *Text; ++Text)
    {
        if (!PduFindLetter(*Text, Septets))
            return TRUE;
    }
    return FALSE;
}

/* Returns how much of the text fits into one message. Neither an escape nor a surrogate pair is torn apart. */
static
ULONG
PduTakePart(
    _In_z_ const WCHAR *Text,
    _In_ BOOLEAN Wide,
    _In_ BOOLEAN Joined)
{
    ULONG Limit, Used = 0, Count = 0, Size;
    UCHAR Septets[2];

    if (Wide)
        Limit = (PDU_USER_BYTES - (Joined ? PDU_JOIN_SIZE : 0)) / 2;
    else
        Limit = PDU_USER_SEPTETS - (Joined ? PDU_JOIN_SEPTETS : 0);
    while (Text[Count])
    {
        if (Wide)
            Size = ((Text[Count] & 0xfc00) == 0xd800 && (Text[Count + 1] & 0xfc00) == 0xdc00) ? 2 : 1;
        else
            Size = PduFindLetter(Text[Count], Septets);
        ASSERT(Size);
        if (Used + Size > Limit)
            break;
        Used += Size;
        Count += Wide ? Size : 1;
    }
    return Count;
}

ULONG
PduCountParts(
    _In_z_ const WCHAR *Text)
{
    BOOLEAN Wide = PduNeedsWide(Text);
    ULONG Count = 0;

    if (!Text[PduTakePart(Text, Wide, FALSE)])
        return 1;
    while (*Text && Count <= PDU_PART_COUNT)
    {
        Text += PduTakePart(Text, Wide, TRUE);
        ++Count;
    }
    return Count > PDU_PART_COUNT ? 0 : Count;
}

static
VOID
PduPutSeptet(
    _Inout_ PUCHAR Data,
    _In_ ULONG Position,
    _In_ UCHAR Septet)
{
    ULONG Bit = Position * 7, Value = (ULONG)Septet << (Bit % 8);

    ASSERT(Septet < 128);
    ASSERT(Position < PDU_USER_SEPTETS);
    Data[Bit / 8] |= (UCHAR)Value;
    if (Value >> 8)
        Data[Bit / 8 + 1] |= (UCHAR)(Value >> 8);
}

static
UCHAR
PduGetSeptet(
    _In_ const UCHAR *Data,
    _In_ ULONG Position)
{
    ULONG Bit = Position * 7, Value = Data[Bit / 8];

    if (Bit % 8 > 1)
        Value |= (ULONG)Data[Bit / 8 + 1] << 8;
    return (Value >> (Bit % 8)) & 0x7f;
}

/* Digits lie in pairs, the first one in the lower half */
static
ULONG
PduPutNumber(
    _Out_writes_bytes_(PDU_NUMBER_LENGTH / 2 + 2) PUCHAR Data,
    _In_z_ const WCHAR *Number)
{
    ULONG Count, Digit;

    Data[1] = PDU_NUMBER_NATIONAL;
    if (*Number == '+')
    {
        Data[1] = PDU_NUMBER_INTERNATIONAL;
        ++Number;
    }
    for (Count = 0; Number[Count]; ++Count)
    {
        if (Count == PDU_NUMBER_LENGTH)
            return 0;
        if (Number[Count] >= '0' && Number[Count] <= '9')
            Digit = Number[Count] - '0';
        else if (Number[Count] == '*')
            Digit = 10;
        else if (Number[Count] == '#')
            Digit = 11;
        else
            return 0;
        if (Count % 2)
            Data[2 + Count / 2] = (UCHAR)((Data[2 + Count / 2] & 0x0f) | (Digit << 4));
        else
            Data[2 + Count / 2] = (UCHAR)(0xf0 | Digit);
    }
    Data[0] = (UCHAR)Count;
    return Count ? 2 + (Count + 1) / 2 : 0;
}

ULONG
PduEncode(
    _In_z_ const WCHAR *Number,
    _In_z_ const WCHAR *Text,
    _In_ UCHAR Reference,
    _In_ ULONG Part,
    _Out_writes_bytes_(PDU_MAXIMUM) PUCHAR Pdu)
{
    ULONG Parts = PduCountParts(Text), Used, Index, Take, Position = 0, Size;
    BOOLEAN Wide = PduNeedsWide(Text), Joined = Parts > 1;
    UCHAR Septets[2];
    PUCHAR User;

    if (Part >= Parts)
        return 0;
    for (Index = 0; Index < Part; ++Index)
        Text += PduTakePart(Text, Wide, TRUE);
    Take = PduTakePart(Text, Wide, Joined);

    /* No service center: the modem takes that of the card. Then kind, reference, number, protocol and coding. */
    RtlZeroMemory(Pdu, PDU_MAXIMUM);
    Pdu[1] = PDU_KIND_SUBMIT | (Joined ? PDU_HAS_HEADER : 0);
    Pdu[2] = 0;
    Size = PduPutNumber(Pdu + 3, Number);
    if (!Size)
        return 0;
    Used = 3 + Size + 1;
    Pdu[Used++] = Wide ? PDU_CODING_WIDE : 0;
    User = Pdu + Used + 1;
    if (Joined)
    {
        User[0] = PDU_JOIN_SIZE - 1;
        User[1] = 0;
        User[2] = 3;
        User[3] = Reference;
        User[4] = (UCHAR)Parts;
        User[5] = (UCHAR)(Part + 1);
        Position = Wide ? PDU_JOIN_SIZE : PDU_JOIN_SEPTETS;
    }
    for (Index = 0; Index < Take; ++Index)
    {
        if (Wide)
        {
            User[Position++] = (UCHAR)(Text[Index] >> 8);
            User[Position++] = (UCHAR)Text[Index];
            continue;
        }
        Size = PduFindLetter(Text[Index], Septets);
        PduPutSeptet(User, Position++, Septets[0]);
        if (Size == 2)
            PduPutSeptet(User, Position++, Septets[1]);
    }
    Pdu[Used++] = (UCHAR)Position;
    Used += Wide ? Position : (Position * 7 + 7) / 8;
    ASSERT(Used <= PDU_MAXIMUM);
    return Used;
}

static
ULONG
PduGetSeptets(
    _Out_writes_(Capacity) WCHAR *Text,
    _In_ ULONG Capacity,
    _In_ const UCHAR *Data,
    _In_ ULONG First,
    _In_ ULONG End)
{
    ULONG Count = 0, Index;
    BOOLEAN Escaped = FALSE;
    UCHAR Septet;

    for (; First < End && Count + 1 < Capacity; ++First)
    {
        Septet = PduGetSeptet(Data, First);
        if (Septet == PDU_ESCAPE && !Escaped)
        {
            Escaped = TRUE;
            continue;
        }
        Text[Count] = (Septet == PDU_ESCAPE) ? ' ' : PduAlphabet[Septet];
        for (Index = 0; Escaped && Index < RTL_NUMBER_OF(PduExtension); ++Index)
        {
            if (PduExtension[Index].Code == Septet)
                Text[Count] = PduExtension[Index].Letter;
        }
        Escaped = FALSE;
        ++Count;
    }
    Text[Count] = 0;
    return Count;
}

static
UCHAR
PduGetPair(
    _In_ UCHAR Value)
{
    return (UCHAR)((Value & 0x0f) * 10 + (Value >> 4));
}

static
VOID
PduGetSender(
    _Inout_ PPDU_MESSAGE Message,
    _In_ const UCHAR *Data)
{
    static const CHAR Digits[] = "0123456789*#abc";
    ULONG Index, Count = 0, Digit;

    if ((Data[1] & PDU_NUMBER_TYPE) == PDU_NUMBER_TYPE_TEXT)
    {
        PduGetSeptets(Message->Sender, RTL_NUMBER_OF(Message->Sender), Data + 2, 0, Data[0] * 4 / 7);
        return;
    }
    if ((Data[1] & PDU_NUMBER_TYPE) == PDU_NUMBER_TYPE_FOREIGN)
        Message->Sender[Count++] = '+';
    for (Index = 0; Index < Data[0]; ++Index)
    {
        Digit = (Data[2 + Index / 2] >> (Index % 2 * 4)) & 0x0f;
        if (Digit < sizeof(Digits) - 1)
            Message->Sender[Count++] = Digits[Digit];
    }
    ASSERT(Count < RTL_NUMBER_OF(Message->Sender));
    Message->Sender[Count] = 0;
}

/* The parts of a header: kind, length, contents */
static
VOID
PduGetHeader(
    _Inout_ PPDU_MESSAGE Message,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Offset = 0;
    const UCHAR *Entry;

    while (Offset + 2 <= Length && Data[Offset + 1] <= Length - Offset - 2)
    {
        Entry = Data + Offset + 2;
        if (Data[Offset] == 0 && Data[Offset + 1] == 3)
        {
            Message->Reference = Entry[0];
            Message->PartCount = Entry[1];
            Message->Part = Entry[2];
        }
        else if (Data[Offset] == 8 && Data[Offset + 1] == 4)
        {
            Message->Reference = (USHORT)((Entry[0] << 8) | Entry[1]);
            Message->PartCount = Entry[2];
            Message->Part = Entry[3];
        }
        Offset += 2 + Data[Offset + 1];
    }
    if (!Message->Part || Message->Part > Message->PartCount)
        Message->Part = Message->PartCount = 1;
}

BOOLEAN
PduDecode(
    _In_reads_bytes_(Length) const UCHAR *Pdu,
    _In_ ULONG Length,
    _Out_ PPDU_MESSAGE Message)
{
    ULONG Offset, Size, Header = 0, Index;
    UCHAR Kind, Coding;
    const UCHAR *User, *Time;

    RtlZeroMemory(Message, sizeof(*Message));
    Message->Part = Message->PartCount = 1;
    if (Length < 3)
        return FALSE;
    Kind = Pdu[0];
    Offset = 1;
    if ((Kind & PDU_KIND_MASK) != PDU_KIND_DELIVER || Pdu[Offset] > PDU_NUMBER_LENGTH)
        return FALSE;
    /* Number, then protocol, coding, seven bytes of time and the length */
    Size = 2 + (Pdu[Offset] + 1) / 2;
    if (Size + 10 > Length - Offset)
        return FALSE;
    PduGetSender(Message, Pdu + Offset);
    Offset += Size + 1;
    Coding = Pdu[Offset++];
    Time = Pdu + Offset;
    Message->Year = 2000 + PduGetPair(Time[0]);
    Message->Month = PduGetPair(Time[1]);
    Message->Day = PduGetPair(Time[2]);
    Message->Hour = PduGetPair(Time[3]);
    Message->Minute = PduGetPair(Time[4]);
    Message->Second = PduGetPair(Time[5]);
    Message->ZoneMinutes = (SHORT)(PduGetPair(Time[6] & 0xf7) * 15);
    if (Time[6] & 0x08)
        Message->ZoneMinutes = -Message->ZoneMinutes;
    Size = Pdu[Offset + 7];
    User = Pdu + Offset + 8;
    Length -= Offset + 8;

    if (Kind & PDU_HAS_HEADER)
    {
        if (!Length || User[0] >= Length)
            return FALSE;
        Header = 1 + User[0];
        PduGetHeader(Message, User + 1, User[0]);
    }
    /* Groups 0 to 3 give the alphabet in bits 2 and 3, 14 is always wide, 15 has it in bit 2 */
    if ((Coding & 0xc0) == 0)
        Index = (Coding >> 2) & 3;
    else if ((Coding & 0xf0) == 0xf0)
        Index = (Coding >> 2) & 1;
    else
        Index = ((Coding & 0xf0) == 0xe0) ? 2 : 0;
    if (Index == 0)
    {
        if (Size > PDU_USER_SEPTETS || (Size * 7 + 7) / 8 > Length)
            return FALSE;
        PduGetSeptets(Message->Text, RTL_NUMBER_OF(Message->Text), User, (Header * 8 + 6) / 7, Size);
        return TRUE;
    }
    if (Size > Length || Size > PDU_USER_BYTES || Header > Size)
        return FALSE;
    if (Index == 2)
    {
        for (Index = 0; Header + 1 < Size; Header += 2)
            Message->Text[Index++] = (WCHAR)((User[Header] << 8) | User[Header + 1]);
    }
    else
    {
        /* Bytes for a program, not for people */
        for (Index = 0; Header < Size; ++Header)
            Message->Text[Index++] = (User[Header] >= ' ' && User[Header] < 0x7f) ? User[Header] : '.';
    }
    return TRUE;
}
