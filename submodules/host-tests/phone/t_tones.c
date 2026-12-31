/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Each tone of a call is started and stopped, and none holds up the end of the call
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/bus/qcmodem/cell.c"
#include "drivers/bus/qcmodem/router.c"
#include <hostrt.h>

static ULONG Done[CELLRADIO_REQUEST_CLASSES], Errors[CELLRADIO_REQUEST_CLASSES];
static PQCM_LINK Link;
static const QCM_PEER Modem;
static UCHAR Wire[512];
static ULONG WireLength;

VOID QcmCellChanged(PQCM_LINK Which)
{
    (void)Which;
}

BOOLEAN QcmCellMessage(PQCM_LINK Which, const UCHAR *Pdu, ULONG Length)
{
    (void)Which, (void)Pdu, (void)Length;
    return TRUE;
}

VOID QcmCellRequestDone(PQCM_LINK Which, ULONG Class, ULONG Error)
{
    (void)Which;
    ++Done[Class];
    Errors[Class] = Error;
}

NTSTATUS QcmLinkQueue(PQCM_LINK Which, ULONG Channel, const VOID *Header, ULONG HeaderLength, const VOID *Payload, ULONG Length)
{
    (void)Channel, (void)Header, (void)HeaderLength;
    HOST_CHECK(Which == Link && Length <= sizeof(Wire));
    RtlCopyMemory(Wire, Payload, Length);
    WireLength = Length;
    return STATUS_SUCCESS;
}

/* The modem's answer to a request, with a result that says success or error 3 */
static VOID Answer(USHORT Id, USHORT Transaction, BOOLEAN Fails)
{
    UCHAR Data[14] = { QCM_RESPONSE, (UCHAR)Transaction, (UCHAR)(Transaction >> 8), (UCHAR)Id, (UCHAR)(Id >> 8), 7, 0, 2, 4, 0, Fails, 0, Fails ? 3 : 0, 0 };

    QcmCellMessageArrived(Link, NULL, Link->Cell.LocalPort, Link->Cell.Ports[QcmCellVoice], Data, sizeof(Data));
}

int main(void)
{
    static const UCHAR Start[] = { 0x29, 0x00, 5, 0, 0x01, 2, 0, 7, '1' }, Stop[] = { 0x2a, 0x00, 4, 0, 0x01, 1, 0, 7 };
    USHORT Number;

    Link = calloc(1, sizeof(*Link));
    HOST_CHECK(Link != NULL);
    Link->Peer = &Modem;
    Link->Cell.LocalPort = 5;
    HOST_CHECK(QcmCellSendTones(Link, 7, "1") == STATUS_DEVICE_NOT_READY);
    Link->Cell.Ports[QcmCellVoice] = 9;

    HOST_CHECK(QcmCellSendTones(Link, 7, "") == STATUS_INVALID_PARAMETER);
    HOST_CHECK(QcmCellSendTones(Link, 7, "1+") == STATUS_INVALID_PARAMETER);
    HOST_CHECK(QcmCellSendTones(Link, 7, "a") == STATUS_INVALID_PARAMETER);

    QcmCellPoll(Link, 1000);
    HOST_CHECK(QcmCellSendTones(Link, 7, "1#") == STATUS_SUCCESS);
    HOST_CHECK(WireLength == 3 + sizeof(Start) && !memcmp(Wire + 3, Start, sizeof(Start)));
    HOST_CHECK(QcmCellSendTones(Link, 7, "2") == STATUS_DEVICE_BUSY);
    Answer(0x29, Link->Transaction, FALSE);
    Number = Link->Transaction;
    HOST_CHECK(QcmCellSendTones(Link, 7, "2") == STATUS_DEVICE_BUSY);
    /* Shorter tones can be lost */
    QcmCellPoll(Link, 1069);
    HOST_CHECK(Link->Transaction == Number);
    QcmCellPoll(Link, 1250);
    HOST_CHECK(Link->Transaction != Number && WireLength == 3 + sizeof(Stop) && !memcmp(Wire + 3, Stop, sizeof(Stop)));
    HOST_CHECK(!Done[CELLRADIO_CLASS_TONES]);
    Answer(0x2a, Link->Transaction, FALSE);
    Number = Link->Transaction;
    QcmCellPoll(Link, 1314);
    HOST_CHECK(Link->Transaction == Number);
    QcmCellPoll(Link, 1500);
    HOST_CHECK(Link->Transaction != Number && Wire[3] == 0x29 && Wire[3 + sizeof(Start) - 1] == '#');

    /* The call is ended while the modem still plays */
    Number = Link->Transaction;
    HOST_CHECK(QcmCellEnd(Link, 7) == STATUS_SUCCESS);
    Answer(QCM_VOICE_END, Link->Transaction, FALSE);
    HOST_CHECK(Done[CELLRADIO_CLASS_CALLS] == 1 && !Errors[CELLRADIO_CLASS_CALLS] && !Done[CELLRADIO_CLASS_TONES]);
    Answer(0x29, Number, TRUE);
    HOST_CHECK(Done[CELLRADIO_CLASS_TONES] == 1 && Errors[CELLRADIO_CLASS_TONES] == 3 && Done[CELLRADIO_CLASS_CALLS] == 1);

    /* The last tone is over before the request is done */
    HOST_CHECK(QcmCellSendTones(Link, 7, "0") == STATUS_SUCCESS);
    Answer(0x29, Link->Transaction, FALSE);
    HOST_CHECK(Done[CELLRADIO_CLASS_TONES] == 1);
    QcmCellPoll(Link, 2000);
    Answer(0x2a, Link->Transaction, FALSE);
    HOST_CHECK(Done[CELLRADIO_CLASS_TONES] == 2 && !Errors[CELLRADIO_CLASS_TONES]);

    /* The modem fails */
    HOST_CHECK(QcmCellSendTones(Link, 7, "12") == STATUS_SUCCESS);
    Answer(0x29, Link->Transaction, FALSE);
    QcmCellStop(Link);
    HOST_CHECK(Done[CELLRADIO_CLASS_TONES] == 3 && Errors[CELLRADIO_CLASS_TONES] == CELLRADIO_ERROR_NO_ANSWER && !Link->Cell.ToneKeys[0]);
    free(Link);
    return HOST_CHECK_DONE();
}
