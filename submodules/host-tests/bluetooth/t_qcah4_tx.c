/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Drive HCI writes with delayed or absent IBS acknowledgements
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define ASSERT assert
#include "h4.h"
#include "stream.h"
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG;
typedef void *PVOID, *WDFREQUEST;
typedef int NTSTATUS;
typedef struct { ULONG DataLen; unsigned char Type, Data[1028]; } PACKET, *PBTHX_HCI_READ_WRITE_CONTEXT;
typedef struct { PVOID Port; } DEVICE;
typedef struct { DEVICE *Parent; int Awake; unsigned char Tx[1029]; } QCA_RADIO;
#define QCA_HEADER 5
#define TRUE 1
#define FALSE 0
#define NT_SUCCESS(x) ((x) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_IO_TIMEOUT -1
#define STATUS_INVALID_BUFFER_SIZE -2
#define STATUS_INVALID_PARAMETER -3
#define HciPacketCommand 1
#define HciPacketAclData 2
#define RtlCopyMemory memcpy
#define DPRINT1(...) ((void)0)
static ULONG Now, WakeAt, Signals, Writes, Out, Last;
#define KeStallExecutionProcessor(n) (Now += (n))
#define KeQueryInterruptTime() ((ULONGLONG)Now * 10)
#define QcaPause() (Now += 1000)

static NTSTATUS QcaBuffer(WDFREQUEST Request, int Output, size_t Size, PVOID *Buffer)
{
    *Buffer = Output ? &Out : Request;
    return Size <= (Output ? sizeof(Out) : sizeof(PACKET)) ? 0 : -1;
}

static int QcaSignal(QCA_RADIO *Radio, unsigned char Byte)
{
    assert(!Radio->Awake && Byte == 0xfd);
    if (Signals && Now - Last < 100000)
        return 0;
    Last = Now;
    Signals++;
    return 1;
}

static NTSTATUS QcaPump(QCA_RADIO *Radio)
{
    if (Now >= WakeAt)
    {
        QCA_FRAME Frame = {0};
        Radio->Awake = QcaReceive(&Frame, 0xfc) == QcaRxAck;
    }
    return 0;
}

static int QcaSend(PVOID Port, const unsigned char *Data, ULONG Size)
{
    static const unsigned char Expected[] = {1, 3, 12, 0};
    (void)Port;
    assert(Size == sizeof(Expected) && !memcmp(Data, Expected, Size));
    Writes++;
    return 1;
}

#include "qcah4_tx.h"

int main(void)
{
    DEVICE Dev = {0};
    QCA_RADIO Radio = {&Dev, 0, {0}};
    PACKET Packet = {3, 1, {3, 12, 0}};
    ULONG Written = 0;
    NTSTATUS Status;

    WakeAt = 20000;
    Status = QcaTransmit(&Radio, &Packet, &Written);
    assert(!Status && Signals == 1 && Writes == 1 && Out == 3 && Written == 3);
    Radio.Awake = Signals = Now = 0;
    WakeAt = 150000;
    Status = QcaTransmit(&Radio, &Packet, &Written);
    assert(!Status && Signals == 2 && Writes == 2);
    Radio.Awake = Signals = Now = 0;
    WakeAt = UINT32_MAX;
    Status = QcaTransmit(&Radio, &Packet, &Written);
    assert(Status == STATUS_IO_TIMEOUT && Writes == 2 && Signals > 1);
    Packet.DataLen = 4;
    Status = QcaTransmit(&Radio, &Packet, &Written);
    assert(Status == STATUS_INVALID_PARAMETER && Writes == 2);
    Packet.DataLen = 1029;
    Status = QcaTransmit(&Radio, &Packet, &Written);
    assert(Status == STATUS_INVALID_BUFFER_SIZE);
    return 0;
}
