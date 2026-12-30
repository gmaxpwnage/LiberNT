/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Qualcomm modem driver finds the sensors, switches them and understands their samples
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/bus/qcmodem/router.c"
#include "drivers/bus/qcmodem/sensors.c"
#include <hostrt.h>

static QCM_LINK *Link;
static ULONG Sensor, Count, Values[QCM_SENSOR_VALUES], Calls;

VOID QcmCopy(PVOID To, const VOID *From, ULONG Length)
{
    RtlCopyMemory(To, From, Length);
}

NTSTATUS QcmLinkQueue(PQCM_LINK Which, ULONG Channel, const VOID *Header, ULONG HeaderLength, const VOID *Data, ULONG Length)
{
    HOST_CHECK(Which == Link && Channel == QCM_CHANNEL_ROUTER);
    return STATUS_SUCCESS;
}

VOID QcmServiceArrived(PQCM_LINK Which, ULONG Service, ULONG Instance, ULONG Port) { }

static VOID Sample(PVOID Context, ULONG Which, const ULONG *Data, ULONG Length)
{
    HOST_CHECK(Context == &Calls);
    Sensor = Which;
    Count = Length;
    RtlCopyMemory(Values, Data, Length * sizeof(ULONG));
    ++Calls;
}

/* One event of a sensor, as the audio processor sends it */
static VOID Event(ULONG64 First, ULONG64 Second, ULONG Id, const QCM_PARTS *Payload)
{
    QCM_PARTS Number = { 0 }, Inner = { 0 }, Whole = { 0 };
    ULONG64 Time = 1;
    UCHAR Report[256];
    USHORT Length;
    QCM_QMI Message;

    QcmAddField(&Number, 1, QCM_FIELD_64_BITS, &First, 8);
    QcmAddField(&Number, 2, QCM_FIELD_64_BITS, &Second, 8);
    QcmAddField(&Inner, 1, QCM_FIELD_32_BITS, &Id, 4);
    QcmAddField(&Inner, 2, QCM_FIELD_64_BITS, &Time, 8);
    QcmAddField(&Inner, 3, QCM_FIELD_BYTES, Payload->Data, Payload->Length);
    QcmAddField(&Whole, 1, QCM_FIELD_BYTES, Number.Data, Number.Length);
    QcmAddField(&Whole, 2, QCM_FIELD_BYTES, Inner.Data, Inner.Length);
    Length = (USHORT)Whole.Length;
    RtlCopyMemory(Report, &Length, 2);
    RtlCopyMemory(Report + 2, Whole.Data, Length);
    QcmQmiStart(&Message, 4, 0, QCM_SENSOR_REPORT);
    QcmQmiAdd(&Message, 2, Report, Length + 2);
    QcmSensorMessage(Link, NULL, 0, 0, Message.Data, Message.Length);
    /* The same cut off anywhere must do no harm */
    for (Length = 0; Length < Message.Length; ++Length)
    {
        PUCHAR Exact = malloc(Length + 1);

        RtlCopyMemory(Exact, Message.Data, Length);
        QcmSensorMessage(Link, NULL, 0, 0, Exact, Length);
        free(Exact);
    }
}

static VOID Found(PCSTR Name, ULONG64 First, ULONG64 Second)
{
    QCM_PARTS Number = { 0 }, Payload = { 0 };

    QcmAddField(&Number, 1, QCM_FIELD_64_BITS, &First, 8);
    QcmAddField(&Number, 2, QCM_FIELD_64_BITS, &Second, 8);
    QcmAddField(&Payload, 1, QCM_FIELD_BYTES, Name, (ULONG)strlen(Name));
    QcmAddField(&Payload, 2, QCM_FIELD_BYTES, Number.Data, Number.Length);
    Event(QCM_SENSOR_DIRECTORY, QCM_SENSOR_DIRECTORY, QCM_SENSOR_FOUND, &Payload);
}

static VOID TestNumbers(VOID)
{
    union { float Float; ULONG Bits; } Value;
    ULONG Number;
    double Wanted;

    for (Number = 0; Number < 1000; ++Number)
    {
        Value.Float = (float)Number;
        HOST_CHECK(QcmNumberToFloat(Number) == Value.Bits);
    }
    for (Value.Float = 1e-6f; Value.Float < 1e12f; Value.Float *= 1.37f)
    {
        Wanted = (double)Value.Float * 10000;
        if (Wanted > MAXLONG)
            Wanted = MAXLONG;
        HOST_CHECK(QcmFloatToNumber(Value.Bits, 10000) == (LONG)Wanted);
        HOST_CHECK(QcmFloatToNumber(Value.Bits | 0x80000000, 10000) == -(LONG)Wanted);
    }
}

/* Near or far is a whole number in a message of its own, followed by the raw value and how reliable it is */
static VOID Proximity(ULONG Id, UCHAR Near)
{
    static const UCHAR Raw[2] = { 0xac, 0x02 }, Reliable = 3;
    QCM_PARTS Payload = { 0 };

    QcmAddField(&Payload, 1, QCM_FIELD_NUMBER, &Near, sizeof(Near));
    QcmAddField(&Payload, 2, QCM_FIELD_NUMBER, Raw, sizeof(Raw));
    QcmAddField(&Payload, 3, QCM_FIELD_NUMBER, &Reliable, sizeof(Reliable));
    Calls = 0;
    Event(0xaaaa, 0xbbbb, Id, &Payload);
}

static VOID TestProximity(VOID)
{
    QCM_PARTS Payload = { 0 };

    Found("proximity", 0xaaaa, 0xbbbb);
    HOST_CHECK(Link->Sensors.Sensors[QcmSensorProximity].Found);
    Proximity(769, 1);
    HOST_CHECK(Calls && Sensor == QcmSensorProximity && Count == 1 && QcmFloatToNumber(Values[0], 10000) == 10000);
    Proximity(769, 0);
    HOST_CHECK(Calls && Sensor == QcmSensorProximity && Count == 1 && QcmFloatToNumber(Values[0], 10000) == 0);
    /* Other messages of the sensor, and one without the field, say nothing */
    Proximity(768, 1);
    HOST_CHECK(!Calls);
    QcmAddField(&Payload, 2, QCM_FIELD_NUMBER, "\x05", 1);
    Event(0xaaaa, 0xbbbb, 769, &Payload);
    HOST_CHECK(!Calls);
    /* The number means something else for other sensors */
    QcmAddField(&Payload, 1, QCM_FIELD_NUMBER, "\x01", 1);
    Event(0x1111, 0x2222, 769, &Payload);
    HOST_CHECK(!Calls);
}

int main(void)
{
    const float Gravity[3] = { 0.5f, -0.25f, 9.75f };
    static const QCM_PEER Peer = { .Node = QCM_NODE_AUDIO };
    QCM_PARTS Payload = { 0 };

    Link = calloc(1, sizeof(*Link));
    Link->Peer = &Peer;
    TestNumbers();
    QcmSensorsArrived(Link, 0x4001);
    HOST_CHECK(Link->Sensors.LocalPort && Link->Sensors.Port == 0x4001);
    Link->Sensors.Sample = Sample;
    Link->Sensors.Context = &Calls;

    Found("accel", 0x1111, 0x2222);
    Found("accel", 0x3333, 0x4444);
    Found("something", 0x5555, 0x6666);
    Found("ambient_light", 0x7777, 0x8888);
    HOST_CHECK(Link->Sensors.Sensors[QcmSensorAccelerometer].Found && Link->Sensors.Sensors[QcmSensorAccelerometer].Number[0] == 0x1111);
    HOST_CHECK(Link->Sensors.Sensors[QcmSensorLight].Found && !Link->Sensors.Sensors[QcmSensorGyroscope].Found);

    /* Only sensors that exist are switched, and only once */
    Link->Sensors.Sensors[QcmSensorAccelerometer].Wanted = 10;
    Link->Sensors.Sensors[QcmSensorGyroscope].Wanted = 10;
    QcmSensorsPoll(Link);
    HOST_CHECK(Link->Sensors.Sensors[QcmSensorAccelerometer].Running == 10 && !Link->Sensors.Sensors[QcmSensorGyroscope].Running);

    QcmAddField(&Payload, 1, QCM_FIELD_BYTES, Gravity, sizeof(Gravity));
    Calls = 0;
    Event(0x1111, 0x9999, QCM_SENSOR_SAMPLE, &Payload);
    HOST_CHECK(!Calls);
    Event(0x1111, 0x2222, QCM_SENSOR_SAMPLE, &Payload);
    HOST_CHECK(Calls && Sensor == QcmSensorAccelerometer && Count == 3 && !memcmp(Values, Gravity, sizeof(Gravity)));
    HOST_CHECK(QcmFloatToNumber(Values[2], 10000) == 97500);
    TestProximity();
    Link->Sensors.Sensors[QcmSensorAccelerometer].Wanted = 0;
    QcmSensorsPoll(Link);
    HOST_CHECK(!Link->Sensors.Sensors[QcmSensorAccelerometer].Running);
    free(Link);
    return HOST_CHECK_DONE();
}
