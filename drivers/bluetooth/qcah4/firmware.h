/*
 * PROJECT:     LiberNT Qualcomm Bluetooth
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Validate WCN3990 RAM patch and configure Bluetooth NVM records
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

static int
QcaPatchValid(const unsigned char *Data, unsigned int Length, unsigned int Product, unsigned int Rom)
{
    return Length >= 28 && Data[0] == 1 && (QcaGet32(Data) >> 8u) == Length - 4 &&
           QcaGet32(Data + 4) <= Length - 4 && QcaGet32(Data + 8) <= Length - 28 &&
           Data[14] == 3 && QcaGet16(Data + 16) == Product && QcaGet16(Data + 18) == Rom;
}

static int
QcaPrepareNvm(unsigned char *Data, unsigned int Length, const unsigned char *Address)
{
    unsigned int Offset = 8, End, Tag, Size, Index;
    unsigned char *Mac = NULL, *Uart = NULL, *SleepMask = NULL;

    if (Length < 12 || Data[0] != 4 || (QcaGet32(Data) >> 8u) != Length - 4 || Data[4] != 2)
        return 0;
    End = 8 + (QcaGet32(Data + 4) >> 8u);
    if (End > Length - 4 || Data[End] != 3 || (QcaGet32(Data + End) >> 8u) != Length - End - 4)
        return 0;

    while (Offset < End)
    {
        if (End - Offset < 12)
            return 0;
        Tag = QcaGet16(Data + Offset);
        Size = QcaGet16(Data + Offset + 2);
        Offset += 12;
        if (Size > End - Offset)
            return 0;
        switch (Tag)
        {
            case 2:
                if (Mac || Size != 6)
                    return 0;
                Mac = Data + Offset;
                break;
            case 17:
                if (Uart || Size < 3)
                    return 0;
                Uart = Data + Offset;
                break;
            case 27:
                if (SleepMask || !Size)
                    return 0;
                SleepMask = Data + Offset;
                break;
            default:
                break;
        }
        Offset += Size;
    }
    if (!Mac || !Uart || !SleepMask)
        return 0;
    for (Index = 0; Index < 6; ++Index)
        Mac[Index] = Address[Index];
    Uart[0] |= 0x80u;
    Uart[2] = 0;
    SleepMask[0] |= 1u;
    return 1;
}
