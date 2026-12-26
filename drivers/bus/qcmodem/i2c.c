/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reaches the sound chips over their serial bus
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

/* Serial engine of the SDM670, as in qcomtouch */
#define GENI_FORCE_DEFAULT          0x020
#define GENI_OUTPUT_CTRL            0x024
#define GENI_CGC_CTRL               0x028
#define GENI_SER_M_CLK_CFG          0x048
#define GENI_FW_REVISION            0x068
#define GENI_FW_PROTOCOL_I2C        3
#define GENI_CLK_SEL                0x07C
#define GENI_BYTE_GRAN              0x254
#define GENI_DMA_MODE_EN            0x258
#define GENI_TX_PACKING_CFG0        0x260
#define GENI_TX_PACKING_CFG1        0x264
#define GENI_I2C_TX_LENGTH          0x26C
#define GENI_I2C_RX_LENGTH          0x270
#define GENI_I2C_SCL_COUNTERS       0x278
#define GENI_RX_PACKING_CFG0        0x284
#define GENI_RX_PACKING_CFG1        0x288
#define GENI_M_CMD0                 0x600
#define GENI_M_CMD_CTRL             0x604
#define GENI_M_CMD_ABORT            (1UL << 1)
#define GENI_M_IRQ_STATUS           0x610
#define GENI_M_IRQ_EN               0x614
#define GENI_M_IRQ_CLEAR            0x618
#define GENI_TX_FIFO                0x700
#define GENI_RX_FIFO                0x780
#define GENI_RX_FIFO_STATUS         0x804
#define GENI_RX_FIFO_WORDS          0x01FFFFFFUL
#define GENI_TX_WATERMARK           0x80C
#define GENI_RX_WATERMARK           0x810
#define GENI_GSI_EVENT_EN           0xE18
#define GENI_IRQ_EN                 0xE1C
#define GENI_M_DONE                 (1UL << 0)
#define GENI_M_ABORTED              (1UL << 5)
#define GENI_M_RX_LAST              (1UL << 27)
#define GENI_M_RX_WATERMARK         (1UL << 26)
#define GENI_M_TX_WATERMARK         (1UL << 30)
#define GENI_M_ERRORS               0x0000340EUL
#define GENI_I2C_WRITE              (1UL << 27)
#define GENI_I2C_READ               (2UL << 27)
#define GENI_I2C_KEEP_BUS           (1UL << 2)
#define GENI_I2C_ADDRESS(a)         ((ULONG)(a) << 9)
#define GENI_I2C_CLOCK_400K         ((2UL << 4) | 1)
#define GENI_I2C_COUNTERS_400K      ((5UL << 20) | (12UL << 10) | 24)
#define GENI_PACKING_4X8_LOW        0x0007F8FEUL
#define GENI_PACKING_4X8_HIGH       0x000FFEFEUL

#define QCM_BUS_RETRIES             5000

static
ULONG
QcmBusGet(
    _In_ PUCHAR Bus,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Bus + Offset));
}

static
VOID
QcmBusSet(
    _In_ PUCHAR Bus,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Bus + Offset), Value);
}

/* The clocks of the engine must run */
NTSTATUS
QcmBusOpen(
    _In_ PUCHAR Bus)
{
    ULONG Revision = QcmBusGet(Bus, GENI_FW_REVISION);

    if (((Revision >> 8) & 0xFF) != GENI_FW_PROTOCOL_I2C)
    {
        DPRINT1("qcmodem: the serial engine of the sound chips is not set up for I2C: %lx\n", Revision);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    QcmBusSet(Bus, GENI_GSI_EVENT_EN, 0);
    QcmBusSet(Bus, GENI_IRQ_EN, 0);
    QcmBusSet(Bus, GENI_M_IRQ_CLEAR, MAXULONG);
    QcmBusSet(Bus, GENI_CGC_CTRL, QcmBusGet(Bus, GENI_CGC_CTRL) | 0x7F);
    QcmBusSet(Bus, GENI_OUTPUT_CTRL, 0x7F);
    QcmBusSet(Bus, GENI_FORCE_DEFAULT, 1);
    QcmBusSet(Bus, GENI_DMA_MODE_EN, QcmBusGet(Bus, GENI_DMA_MODE_EN) & ~1UL);
    QcmBusSet(Bus, GENI_TX_PACKING_CFG0, GENI_PACKING_4X8_LOW);
    QcmBusSet(Bus, GENI_TX_PACKING_CFG1, GENI_PACKING_4X8_HIGH);
    QcmBusSet(Bus, GENI_RX_PACKING_CFG0, GENI_PACKING_4X8_LOW);
    QcmBusSet(Bus, GENI_RX_PACKING_CFG1, GENI_PACKING_4X8_HIGH);
    QcmBusSet(Bus, GENI_BYTE_GRAN, 0);
    QcmBusSet(Bus, GENI_RX_WATERMARK, 1);
    QcmBusSet(Bus, GENI_TX_WATERMARK, 0);
    QcmBusSet(Bus, GENI_M_IRQ_EN, GENI_M_DONE | GENI_M_ABORTED | GENI_M_RX_LAST | GENI_M_RX_WATERMARK | GENI_M_TX_WATERMARK | GENI_M_ERRORS);
    QcmBusSet(Bus, GENI_CLK_SEL, 0);
    QcmBusSet(Bus, GENI_SER_M_CLK_CFG, GENI_I2C_CLOCK_400K);
    QcmBusSet(Bus, GENI_I2C_SCL_COUNTERS, GENI_I2C_COUNTERS_400K);
    return STATUS_SUCCESS;
}

static
NTSTATUS
QcmBusTransfer(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip,
    _In_ BOOLEAN Read,
    _In_ BOOLEAN KeepBus,
    _Inout_ PUCHAR Buffer,
    _In_ ULONG Length)
{
    ULONG Status = 0, Words, Word, Index, Done = 0, Retry;

    ASSERT(Length != 0);
    QcmBusSet(Bus, GENI_M_IRQ_CLEAR, MAXULONG);
    QcmBusSet(Bus, Read ? GENI_I2C_RX_LENGTH : GENI_I2C_TX_LENGTH, Length);
    QcmBusSet(Bus, GENI_M_CMD0, (Read ? GENI_I2C_READ : GENI_I2C_WRITE) | GENI_I2C_ADDRESS(Chip) | (KeepBus ? GENI_I2C_KEEP_BUS : 0));
    if (!Read)
        QcmBusSet(Bus, GENI_TX_WATERMARK, 1);

    for (Retry = 0; Retry < QCM_BUS_RETRIES; ++Retry)
    {
        Status = QcmBusGet(Bus, GENI_M_IRQ_STATUS);
        if (Status & GENI_M_ERRORS)
            break;
        if (Read)
        {
            Words = QcmBusGet(Bus, GENI_RX_FIFO_STATUS) & GENI_RX_FIFO_WORDS;
            while (Words-- && Done < Length)
            {
                Word = QcmBusGet(Bus, GENI_RX_FIFO);
                for (Index = 0; Index < sizeof(Word) && Done < Length; ++Index)
                    Buffer[Done++] = (UCHAR)(Word >> (8 * Index));
            }
        }
        else if (Done < Length && (Status & GENI_M_TX_WATERMARK))
        {
            for (Index = 0, Word = 0; Index < sizeof(Word) && Done < Length; ++Index)
                Word |= (ULONG)Buffer[Done++] << (8 * Index);
            QcmBusSet(Bus, GENI_TX_FIFO, Word);
            if (Done == Length)
                QcmBusSet(Bus, GENI_TX_WATERMARK, 0);
        }
        QcmBusSet(Bus, GENI_M_IRQ_CLEAR, Status);
        if (Status & GENI_M_DONE)
            return Done == Length ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
        KeStallExecutionProcessor(5);
    }
    DPRINT1("qcmodem: sound chip %x does not answer, %lx\n", Chip, Status);
    QcmBusSet(Bus, GENI_TX_WATERMARK, 0);
    QcmBusSet(Bus, GENI_M_CMD_CTRL, GENI_M_CMD_ABORT);
    for (Retry = 0; Retry < 1000 && !(QcmBusGet(Bus, GENI_M_IRQ_STATUS) & GENI_M_ABORTED); ++Retry)
        KeStallExecutionProcessor(10);
    QcmBusSet(Bus, GENI_M_IRQ_CLEAR, MAXULONG);
    return STATUS_IO_DEVICE_ERROR;
}

/* Registers and values of these chips have 32 bits, highest byte first */
static
VOID
QcmBusStore(
    _Out_writes_bytes_(4) PUCHAR Bytes,
    _In_ ULONG Value)
{
    Bytes[0] = (UCHAR)(Value >> 24);
    Bytes[1] = (UCHAR)(Value >> 16);
    Bytes[2] = (UCHAR)(Value >> 8);
    Bytes[3] = (UCHAR)Value;
}

NTSTATUS
QcmChipRead(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip,
    _In_ ULONG Register,
    _Out_ PULONG Value)
{
    UCHAR Bytes[4];
    NTSTATUS Status;

    *Value = 0;
    QcmBusStore(Bytes, Register);
    Status = QcmBusTransfer(Bus, Chip, FALSE, TRUE, Bytes, sizeof(Bytes));
    if (NT_SUCCESS(Status))
        Status = QcmBusTransfer(Bus, Chip, TRUE, FALSE, Bytes, sizeof(Bytes));
    if (NT_SUCCESS(Status))
        *Value = ((ULONG)Bytes[0] << 24) | ((ULONG)Bytes[1] << 16) | ((ULONG)Bytes[2] << 8) | Bytes[3];
    return Status;
}

NTSTATUS
QcmChipWrite(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip,
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    UCHAR Bytes[8];

    QcmBusStore(Bytes, Register);
    QcmBusStore(Bytes + 4, Value);
    return QcmBusTransfer(Bus, Chip, FALSE, FALSE, Bytes, sizeof(Bytes));
}
