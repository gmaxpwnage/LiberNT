/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sensors behind the audio processor: finds them, switches them, and takes their samples
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#define QCM_SENSOR_REQUEST          0x20
#define QCM_SENSOR_REPORT           0x21
#define QCM_SENSOR_REPORT_DATA      2

/* The sensor that knows the others. Both halves of its number are the same. */
#define QCM_SENSOR_DIRECTORY        0xabababababababab
#define QCM_SENSOR_FIND             512
#define QCM_SENSOR_FOUND            768
#define QCM_SENSOR_START            513
#define QCM_SENSOR_START_CHANGES    514
#define QCM_SENSOR_STOP             10
#define QCM_SENSOR_SAMPLE           1025
/* The proximity sensor has a message of its own */
#define QCM_SENSOR_PROXIMITY        769

/* Kinds of values in a message (Protocol Buffers encoding) */
#define QCM_FIELD_NUMBER            0
#define QCM_FIELD_64_BITS           1
#define QCM_FIELD_BYTES             2
#define QCM_FIELD_32_BITS           5

typedef struct _QCM_FIELD
{
    ULONG Id;
    ULONG Kind;
    ULONG64 Value;
    const UCHAR *Data;
    ULONG Length;
} QCM_FIELD, *PQCM_FIELD;

typedef struct _QCM_PARTS
{
    ULONG Length;
    UCHAR Data[128];
} QCM_PARTS, *PQCM_PARTS;

static const struct
{
    PCSTR Name;
    BOOLEAN OnlyChanges;
} QcmSensorTypes[QcmSensorCount] =
{
    { "accel", FALSE },
    { "gyro", FALSE },
    { "mag", FALSE },
    { "pressure", FALSE },
    { "ambient_light", TRUE },
    { "proximity", TRUE }
};

static
BOOLEAN
QcmReadNumber(
    _Inout_ const UCHAR **Data,
    _Inout_ PULONG Length,
    _Out_ PULONG64 Value)
{
    ULONG Shift;
    UCHAR Byte;

    *Value = 0;
    for (Shift = 0; Shift < 64 && *Length; Shift += 7)
    {
        Byte = *(*Data)++;
        --*Length;
        *Value |= (ULONG64)(Byte & 0x7f) << Shift;
        if (!(Byte & 0x80))
            return TRUE;
    }
    return FALSE;
}

static
BOOLEAN
QcmNextField(
    _Inout_ const UCHAR **Data,
    _Inout_ PULONG Length,
    _Out_ PQCM_FIELD Field)
{
    ULONG64 Tag;
    ULONG Size;

    RtlZeroMemory(Field, sizeof(*Field));
    if (!QcmReadNumber(Data, Length, &Tag))
        return FALSE;
    Field->Id = (ULONG)(Tag >> 3);
    Field->Kind = (ULONG)Tag & 7;
    switch (Field->Kind)
    {
        case QCM_FIELD_NUMBER:
            return QcmReadNumber(Data, Length, &Field->Value);
        case QCM_FIELD_64_BITS:
        case QCM_FIELD_32_BITS:
            Size = Field->Kind == QCM_FIELD_64_BITS ? sizeof(ULONG64) : sizeof(ULONG);
            break;
        case QCM_FIELD_BYTES:
            if (!QcmReadNumber(Data, Length, &Field->Value) || Field->Value > *Length)
                return FALSE;
            Size = (ULONG)Field->Value;
            break;
        default:
            return FALSE;
    }
    if (Size > *Length)
        return FALSE;
    Field->Data = *Data;
    Field->Length = Size;
    if (Field->Kind != QCM_FIELD_BYTES)
        RtlCopyMemory(&Field->Value, *Data, Size);
    *Data += Size;
    *Length -= Size;
    return TRUE;
}

/* All fields and lengths here are below 128, so that each takes one byte */
static
VOID
QcmAddField(
    _Inout_ PQCM_PARTS Parts,
    _In_ UCHAR Id,
    _In_ UCHAR Kind,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    ASSERT(Id < 16 && Length < 128 && Parts->Length + 2 + Length <= sizeof(Parts->Data));
    Parts->Data[Parts->Length++] = (Id << 3) | Kind;
    if (Kind == QCM_FIELD_BYTES)
        Parts->Data[Parts->Length++] = (UCHAR)Length;
    RtlCopyMemory(Parts->Data + Parts->Length, Data, Length);
    Parts->Length += Length;
}

static
NTSTATUS
QcmSensorSend(
    _Inout_ PQCM_LINK Link,
    _In_ const ULONG64 Number[2],
    _In_ ULONG Id,
    _In_ const QCM_PARTS *Payload)
{
    static const UCHAR Processor[4] = { (1 << 3) | QCM_FIELD_NUMBER, 1, (2 << 3) | QCM_FIELD_NUMBER, 0 };
    struct
    {
        USHORT Length;
        UCHAR Data[sizeof(Payload->Data)];
    } Message;
    QCM_PARTS Parts = { 0 }, Whole = { 0 };
    QCM_QMI Request;

    QcmAddField(&Parts, 1, QCM_FIELD_64_BITS, &Number[0], sizeof(ULONG64));
    QcmAddField(&Parts, 2, QCM_FIELD_64_BITS, &Number[1], sizeof(ULONG64));
    QcmAddField(&Whole, 1, QCM_FIELD_BYTES, Parts.Data, Parts.Length);
    QcmAddField(&Whole, 2, QCM_FIELD_32_BITS, &Id, sizeof(Id));
    /* The main processor asks, and wants to be told at once */
    QcmAddField(&Whole, 3, QCM_FIELD_BYTES, Processor, sizeof(Processor));
    Parts.Length = 0;
    QcmAddField(&Parts, 2, QCM_FIELD_BYTES, Payload->Data, Payload->Length);
    QcmAddField(&Whole, 4, QCM_FIELD_BYTES, Parts.Data, Parts.Length);

    Message.Length = (USHORT)Whole.Length;
    RtlCopyMemory(Message.Data, Whole.Data, Whole.Length);
    QcmQmiStart(&Request, QCM_REQUEST, ++Link->Transaction, QCM_SENSOR_REQUEST);
    QcmQmiAdd(&Request, 1, &Message, sizeof(USHORT) + Whole.Length);
    return QcmQmiSend(Link, Link->Sensors.LocalPort, Link->Sensors.Port, &Request);
}

static
VOID
QcmSensorFind(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Sensor)
{
    static const ULONG64 Directory[2] = { QCM_SENSOR_DIRECTORY, QCM_SENSOR_DIRECTORY };
    static const UCHAR Yes = 1;
    QCM_PARTS Payload = { 0 };
    PCSTR Name = QcmSensorTypes[Sensor].Name;

    QcmAddField(&Payload, 1, QCM_FIELD_BYTES, Name, (ULONG)strlen(Name));
    /* Also tells about sensors that come later */
    QcmAddField(&Payload, 2, QCM_FIELD_NUMBER, &Yes, sizeof(Yes));
    QcmSensorSend(Link, Directory, QCM_SENSOR_FIND, &Payload);
}

static
VOID
QcmSensorSwitch(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Index)
{
    PQCM_SENSOR Sensor = &Link->Sensors.Sensors[Index];
    QCM_PARTS Payload = { 0 };
    ULONG Rate = Sensor->Wanted, Id = QCM_SENSOR_STOP;

    if (Rate && QcmSensorTypes[Index].OnlyChanges)
        Id = QCM_SENSOR_START_CHANGES;
    else if (Rate)
    {
        Id = QCM_SENSOR_START;
        Rate = QcmNumberToFloat(Rate);
        QcmAddField(&Payload, 1, QCM_FIELD_32_BITS, &Rate, sizeof(Rate));
    }
    if (NT_SUCCESS(QcmSensorSend(Link, Sensor->Number, Id, &Payload)))
        Sensor->Running = Sensor->Wanted;
}

static
VOID
QcmSensorFound(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG64 Number[2] = { 0 };
    ULONG Index = QcmSensorCount, Size;
    const UCHAR *Part;
    QCM_FIELD Field, Half;

    while (QcmNextField(&Data, &Length, &Field))
    {
        if (Field.Kind != QCM_FIELD_BYTES)
            continue;
        if (Field.Id == 1)
        {
            for (Index = 0; Index < QcmSensorCount; ++Index)
            {
                if (Field.Length == strlen(QcmSensorTypes[Index].Name) && !strncmp((PCSTR)Field.Data, QcmSensorTypes[Index].Name, Field.Length))
                    break;
            }
        }
        /* The first one of a kind is the one to use */
        if (Field.Id == 2 && !Number[0] && !Number[1])
        {
            Part = Field.Data;
            Size = Field.Length;
            while (QcmNextField(&Part, &Size, &Half))
            {
                if (Half.Kind == QCM_FIELD_64_BITS && (Half.Id == 1 || Half.Id == 2))
                    Number[Half.Id - 1] = Half.Value;
            }
        }
    }
    if (Index == QcmSensorCount || (!Number[0] && !Number[1]) || Link->Sensors.Sensors[Index].Found)
        return;
    DPRINT1("qcmodem: found sensor %s\n", QcmSensorTypes[Index].Name);
    Link->Sensors.Sensors[Index].Number[0] = Number[0];
    Link->Sensors.Sensors[Index].Number[1] = Number[1];
    Link->Sensors.Sensors[Index].Found = TRUE;
}

static
VOID
QcmSensorSample(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Index,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PQCM_SENSOR Sensor = &Link->Sensors.Sensors[Index];
    ULONG Count = 0, Position;
    QCM_FIELD Field;

    while (QcmNextField(&Data, &Length, &Field))
    {
        if (Field.Id != 1 || (Field.Kind != QCM_FIELD_BYTES && Field.Kind != QCM_FIELD_32_BITS))
            continue;
        for (Position = 0; Field.Length - Position >= sizeof(ULONG) && Count < QCM_SENSOR_VALUES; Position += sizeof(ULONG))
            RtlCopyMemory(&Sensor->Values[Count++], Field.Data + Position, sizeof(ULONG));
    }
    if (!Count)
        return;
    ++Sensor->Samples;
    if (Link->Sensors.Sample)
        Link->Sensors.Sample(Link->Sensors.Context, Index, Sensor->Values, Count);
}

/* Near is 1 and far is 0, a whole number. The raw value and how reliable it is follow. */
static
VOID
QcmSensorNear(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PQCM_SENSOR Sensor = &Link->Sensors.Sensors[QcmSensorProximity];
    QCM_FIELD Field;

    while (QcmNextField(&Data, &Length, &Field))
    {
        if (Field.Id != 1 || Field.Kind != QCM_FIELD_NUMBER)
            continue;
        Sensor->Values[0] = QcmNumberToFloat(Field.Value != 0);
        ++Sensor->Samples;
        if (Link->Sensors.Sample)
            Link->Sensors.Sample(Link->Sensors.Context, QcmSensorProximity, Sensor->Values, 1);
        return;
    }
}

static
VOID
QcmSensorEvent(
    _Inout_ PQCM_LINK Link,
    _In_ const ULONG64 Number[2],
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const UCHAR *Payload = NULL;
    ULONG Id = 0, PayloadLength = 0, Index;
    QCM_FIELD Field;

    while (QcmNextField(&Data, &Length, &Field))
    {
        if (Field.Id == 1 && Field.Kind == QCM_FIELD_32_BITS)
            Id = (ULONG)Field.Value;
        else if (Field.Id == 3 && Field.Kind == QCM_FIELD_BYTES)
        {
            Payload = Field.Data;
            PayloadLength = Field.Length;
        }
    }
    if (!Payload)
        return;
    if (Number[0] == QCM_SENSOR_DIRECTORY && Number[1] == QCM_SENSOR_DIRECTORY)
    {
        if (Id == QCM_SENSOR_FOUND)
            QcmSensorFound(Link, Payload, PayloadLength);
        return;
    }
    for (Index = 0; Index < QcmSensorCount; ++Index)
    {
        if (!Link->Sensors.Sensors[Index].Found || Link->Sensors.Sensors[Index].Number[0] != Number[0] ||
            Link->Sensors.Sensors[Index].Number[1] != Number[1])
        {
            continue;
        }
        if (Id == QCM_SENSOR_SAMPLE)
            QcmSensorSample(Link, Index, Payload, PayloadLength);
        else if (Id == QCM_SENSOR_PROXIMITY && Index == QcmSensorProximity)
            QcmSensorNear(Link, Payload, PayloadLength);
    }
}

static
VOID
QcmSensorMessage(
    _Inout_ PQCM_LINK Link,
    _In_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const UCHAR *Report, *Part;
    ULONG64 Number[2] = { 0 };
    QCM_FIELD Field, Half;
    USHORT Transaction, Id;
    ULONG Size;
    UCHAR Kind;

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(LocalPort);
    UNREFERENCED_PARAMETER(RemotePort);
    if (!QcmQmiParse(Data, Length, &Kind, &Transaction, &Id) || Id != QCM_SENSOR_REPORT)
        return;
    Report = QcmQmiFind(Data, Length, QCM_SENSOR_REPORT_DATA, sizeof(USHORT), &Size);
    if (!Report)
        return;
    Size -= sizeof(USHORT);
    Length = min(Size, (ULONG)(Report[0] | (Report[1] << 8)));
    Report += sizeof(USHORT);
    while (QcmNextField(&Report, &Length, &Field))
    {
        if (Field.Kind != QCM_FIELD_BYTES)
            continue;
        if (Field.Id == 1)
        {
            Part = Field.Data;
            Size = Field.Length;
            while (QcmNextField(&Part, &Size, &Half))
            {
                if (Half.Kind == QCM_FIELD_64_BITS && (Half.Id == 1 || Half.Id == 2))
                    Number[Half.Id - 1] = Half.Value;
            }
        }
        else if (Field.Id == 2)
            QcmSensorEvent(Link, Number, Field.Data, Field.Length);
    }
}

VOID
QcmSensorsArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port)
{
    ULONG Index;

    if (Link->Sensors.LocalPort)
        return;
    Link->Sensors.LocalPort = QcmRouterOpenPort(Link, QcmSensorMessage, NULL);
    if (!Link->Sensors.LocalPort)
        return;
    Link->Sensors.Port = Port;
    for (Index = 0; Index < QcmSensorCount; ++Index)
        QcmSensorFind(Link, Index);
}

VOID
QcmSensorsPoll(
    _Inout_ PQCM_LINK Link)
{
    PQCM_SENSOR Sensor;
    ULONG Index;

    for (Index = 0; Index < QcmSensorCount; ++Index)
    {
        Sensor = &Link->Sensors.Sensors[Index];
        if (Sensor->Found && Sensor->Running != Sensor->Wanted)
            QcmSensorSwitch(Link, Index);
    }
}

/* The kernel does not use floating point numbers, the sensors do (IEEE 754, 32 bits) */
ULONG
QcmNumberToFloat(
    _In_ ULONG Number)
{
    ULONG Exponent = 23;

    if (!Number)
        return 0;
    ASSERT(Number < (1UL << 24));
    for (; !(Number & (1UL << 23)); --Exponent)
        Number <<= 1;
    return ((Exponent + 127) << 23) | (Number & 0x7fffff);
}

/* The number times Scale, rounded towards zero and limited to 32 bits */
LONG
QcmFloatToNumber(
    _In_ ULONG Float,
    _In_ ULONG Scale)
{
    LONG Shift = (LONG)((Float >> 23) & 0xff) - 150;
    ULONG64 Value = (ULONG64)((Float & 0x7fffff) | 0x800000) * Scale;

    if (Shift < -149 || Shift <= -64)
        return 0;
    if (Shift < 0)
        Value >>= -Shift;
    else if (Shift > 31 || Value > (MAXLONG >> Shift))
        Value = MAXLONG;
    else
        Value <<= Shift;
    if (Value > MAXLONG)
        Value = MAXLONG;
    return (Float >> 31) ? -(LONG)Value : (LONG)Value;
}
