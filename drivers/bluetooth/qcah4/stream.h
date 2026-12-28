/*
 * PROJECT:     LiberNT Qualcomm Bluetooth
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Assemble UART events and ACL payloads between in-band sleep signals
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define QCA_ACL_SIZE 1024
#define QCA_FRAME_SIZE (4 + QCA_ACL_SIZE)

typedef struct _QCA_FRAME
{
    unsigned int Used;
    unsigned int Expected;
    unsigned char Type;
    unsigned char Data[QCA_FRAME_SIZE];
} QCA_FRAME;

typedef enum _QCA_RX
{
    QcaRxMore,
    QcaRxReady,
    QcaRxWake,
    QcaRxAck,
    QcaRxSleep,
    QcaRxError
} QCA_RX;

static QCA_RX
QcaReceive(QCA_FRAME *Frame, unsigned char Byte)
{
    unsigned int Header;

    if (!Frame->Type)
    {
        switch (Byte)
        {
            case 0xfd: return QcaRxWake;
            case 0xfc: return QcaRxAck;
            case 0xfe: return QcaRxSleep;
            case 2:
            case 4:
                Frame->Type = Byte;
                Frame->Used = 0;
                Frame->Expected = 0;
                return QcaRxMore;
            default:
                return QcaRxError;
        }
    }

    if (Frame->Expected > sizeof(Frame->Data) || Frame->Used >= sizeof(Frame->Data))
        return QcaRxError;
    ASSERT(Frame->Used < sizeof(Frame->Data));
    Frame->Data[Frame->Used++] = Byte;
    Header = Frame->Type == 2 ? 4 : 2;
    if (Frame->Used == Header)
    {
        Frame->Expected = Header + (Header == 4 ? QcaGet16(Frame->Data + 2) : Frame->Data[1]);
        if (Frame->Expected > sizeof(Frame->Data))
            return QcaRxError;
    }
    return Frame->Used == Frame->Expected ? QcaRxReady : QcaRxMore;
}
