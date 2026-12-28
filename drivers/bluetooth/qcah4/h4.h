/*
 * PROJECT:     LiberNT Qualcomm Bluetooth
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Synchronous H4 controller identification
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define QCA_TLV_REPLY 0x10000u

typedef struct _QCA_EVENT
{
    unsigned char Bytes[258];
    unsigned int Used;
    /* An ACL packet between the events, which is dropped */
    unsigned char InAcl;
    unsigned char AclHeader[4];
    unsigned int AclUsed;
} QCA_EVENT;

typedef enum _QCA_RESULT
{
    QcaPending,
    QcaComplete,
    QcaRejected,
    QcaInvalid,
    QcaWake
} QCA_RESULT;

static inline unsigned int
QcaGet16(const unsigned char *Data)
{
    return Data[0] | ((unsigned int)Data[1] << 8u);
}

static inline unsigned int
QcaGet32(const unsigned char *Data)
{
    return QcaGet16(Data) | (QcaGet16(Data + 2) << 16u);
}

static inline QCA_RESULT
QcaConsume(QCA_EVENT *Event, unsigned char Byte, unsigned int Opcode)
{
    unsigned char *Frame = Event->Bytes;

    ASSERT(Event->Used < sizeof(Event->Bytes));
    if (Event->InAcl)
    {
        if (Event->AclUsed < sizeof(Event->AclHeader))
            Event->AclHeader[Event->AclUsed] = Byte;
        Event->AclUsed++;
        if (Event->AclUsed >= sizeof(Event->AclHeader) &&
            Event->AclUsed == sizeof(Event->AclHeader) + QcaGet16(Event->AclHeader + 2))
        {
            Event->InAcl = 0;
        }
        return QcaPending;
    }
    /* Without a connection there is no data, but the radio sends its debug log this way */
    if (!Event->Used && Byte == 2)
    {
        Event->InAcl = 1;
        Event->AclUsed = 0;
        return QcaPending;
    }
    if (!Event->Used && Byte != 4)
    {
        if (Byte == 0xfd)
            return QcaWake;
        if (Byte == 0xfc || Byte == 0xfe)
            return QcaPending;
        return QcaInvalid;
    }
    Frame[Event->Used++] = Byte;
    if (Event->Used < 3 || Event->Used < 3u + Frame[2])
        return QcaPending;

    Event->Used = 0;
    if (Frame[1] == 0xff && Opcode == QCA_TLV_REPLY)
        return Frame[2] == 3 && !Frame[3] && Frame[4] == 4 && !Frame[5] ? QcaComplete : QcaRejected;
    if (Frame[1] == 0xff && Opcode == 0xfc00)
        return Frame[2] == 14 && !Frame[3] && Frame[4] == 2 ? QcaComplete : QcaInvalid;
    if (Frame[1] == 0x10)
        return QcaRejected;
    if (Frame[1] == 0x0f)
    {
        if (Frame[2] != 4)
            return QcaInvalid;
        if ((Frame[5] | (Frame[6] << 8)) == (int)Opcode && Frame[3])
            return QcaRejected;
        return QcaPending;
    }
    if (Frame[1] != 0x0e)
        return QcaPending;
    if (Frame[2] == 3 && QcaGet16(Frame + 4) == 0xfc00)
        return QcaPending;
    if (Frame[2] < 4)
        return QcaInvalid;
    if ((Frame[4] | (Frame[5] << 8)) != (int)Opcode)
        return QcaPending;
    if (Frame[6])
        return QcaRejected;
    if (Opcode == 0xfc00)
        return QcaPending;
    switch (Opcode)
    {
        case 0x0c03:
            return Frame[2] == 4 ? QcaComplete : QcaInvalid;
        case 0x1001:
        case 0x1003:
            return Frame[2] == 12 ? QcaComplete : QcaInvalid;
        case 0x1009:
            return Frame[2] == 10 ? QcaComplete : QcaInvalid;
        case 0x1005:
            return Frame[2] == 11 ? QcaComplete : QcaInvalid;
        default:
            return QcaInvalid;
    }
}
