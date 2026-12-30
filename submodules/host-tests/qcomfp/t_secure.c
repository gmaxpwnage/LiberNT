/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The fingerprint driver against a small secure world: files, protected storage and authorization
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#include "drivers/biometrics/qcomfp/secure.c"
#include "drivers/biometrics/qcomfp/service.c"
#include "drivers/biometrics/qcomfp/finger.c"
#include "drivers/biometrics/qcomfp/keeper.c"
#include "drivers/biometrics/qcomfp/capture.c"
#include <hostrt.h>

#define PHYSICAL        0x90000000ULL
#define KEEPER_APP      1
#define FINGER_APP      2
#define DATABASE_BYTES  0x6789

/* The driver writes Area, the secure world Memory; lines go between them only when the driver asks. Clean is what the cache last agreed on */
#define LINE    64
static DECLSPEC_ALIGN(64) UCHAR Area[QFP_AREA_SIZE], Memory[QFP_AREA_SIZE], Clean[QFP_AREA_SIZE];
static UCHAR Database[QFP_DATABASE_LIMIT], Secret[QFP_SECRET_SIZE];
static QFP_SENSOR Sensor;

static enum { Idle, WaitHeader, WaitStray, WaitStore, WaitLoad } Waiting;
static ULONG Pending[QFP_MESSAGE_SIZE / sizeof(ULONG)], PendingSize, StrayListener;
static BOOLEAN Agreed, KeySet, Authorized, HeaderWritten, BreakVerify;
static ULONG Fingers, Writes, Refused, Deleted, StrayFailures;
static ULONG64 Challenge, StartResult;
static ULONG Starts, FullSyncs;
static BOOLEAN Identifying, Poor;
static ULONG Lost, Quick, Captures, Sleeps, Waits, StopAt;

static PVOID At(ULONG64 Physical)
{
    HOST_CHECK(Physical >= PHYSICAL && Physical < PHYSICAL + QFP_AREA_SIZE);
    return Memory + (Physical - PHYSICAL);
}

static VOID MakeFrame(PUCHAR Frame, USHORT Type, USHORT Address, USHORT Blocks)
{
    memset(Frame, 0, QFP_FRAME_SIZE);
    Frame[504] = Address >> 8;
    Frame[505] = (UCHAR)Address;
    Frame[506] = Blocks >> 8;
    Frame[507] = (UCHAR)Blocks;
    Frame[511] = (UCHAR)Type;
}

static NTSTATUS Protected(PQFP_CLIENT Client, PUCHAR Frames, ULONG FrameCount, PUCHAR Answer, ULONG AnswerCount)
{
    HOST_CHECK(Client == &Sensor.Client);
    if (Frames[511] == 3)
    {
        HOST_CHECK(FrameCount == 2 && AnswerCount == 1);
        ++Writes;
    }
    memset(Answer, 0x77, AnswerCount * QFP_FRAME_SIZE);
    return STATUS_SUCCESS;
}

static VOID AskProtectedWrite(VOID)
{
    PULONG Message = (PULONG)(Memory + QFP_PROTECTED_OFFSET);

    memset(Message, 0, QFP_PROTECTED_SIZE);
    Message[0] = 0x103;
    Message[1] = 2;
    Message[2] = 1024;
    Message[3] = 0x18;
    Message[5] = 2;
    MakeFrame((PUCHAR)Message + 0x18, 3, 0x68, 2);
    MakeFrame((PUCHAR)Message + 0x18 + QFP_FRAME_SIZE, 3, 0x68, 2);
}

static LONG RunKeeper(const ULONG *Request, ULONG Size, PULONG Answer)
{
    static UCHAR Handle[58];

    switch (Request[0])
    {
        case 0x207:
            return 0;
        case 0x20E:
            memset(&Answer[1], 0x31, 64);
            return 0;
        case 0x20F:
            HOST_CHECK(Size == 76 && Request[1] == 12 && Request[2] == 1);
            Agreed = ((const UCHAR *)Request)[12] == 0x31 && ((const UCHAR *)Request)[75] == 0x31;
            return Agreed ? 0 : -30;
        case 0x205:
            if (!Agreed)
                return -24;
            Answer[1] = 12;
            Answer[2] = 0x98;
            memset(&Answer[3], 0x42, 0x98);
            return 0;
        case 0x1001:
            if (!HeaderWritten)
                return -30;
            if (Request[6] != 0x20 || Request[7] != 32 || Size != 0x40)
                return -21;
            memset(Handle, 0x5C, sizeof(Handle));
            Answer[1] = 12;
            Answer[2] = sizeof(Handle);
            memcpy(&Answer[3], Handle, sizeof(Handle));
            return 0;
        case 0x1002:
            if (Request[4] != 0x20 || Request[5] != 58 || Request[6] != 0x20 + 58 || Request[7] != 32 || Size != 0x20 + 58 + 32)
                return -21;
            if (BreakVerify || memcmp(&Request[8], Handle, sizeof(Handle)) || memcmp((const UCHAR *)Request + Request[6], Secret, 32))
                return -30;
            Answer[1] = 12;
            Answer[2] = 69;
            memset(&Answer[3], 0, 69);
            memcpy((PUCHAR)&Answer[3] + 1, &Request[2], 8);
            return 0;
        case 0x1003:
            ++Deleted;
            return 0;
    }
    HOST_CHECK(!"unknown order");
    return -1;
}

static VOID RunFinger(VOID)
{
    PQFP_ORDER Order = (PQFP_ORDER)(Memory + QFP_SHARED_OFFSET);
    PULONG List = (PULONG)(Memory + 0x100);

    HOST_CHECK(List[0] == 0x80000004 && List[1] == QFP_SHARED_SIZE);
    Order->Result = 0;
    switch (Order->Group << 8 | Order->Command)
    {
        case 0x0A05:
            ++Sleeps;
            break;
        case 0x0A02: case 0x0A03:
            break;
        case 0x0A01:
            Order->Result = Lost ? QFP_RESULT_WAIT_AGAIN : 0;
            Lost -= Lost != 0;
            break;
        case 0x0A04:
            ++Captures;
            Order->Result = Quick ? QFP_RESULT_TOO_FAST : 0;
            Quick -= Quick != 0;
            break;
        case 0x0A00: case 0x0B06: case 0x0B09: case 0x0B00:
            break;
        case 0x0B01:
            Order->Result = 0x10F;
            Order->Value = 7;
            break;
        case 0x0B02:
            Order->Result = Authorized ? 0 : -201;
            Order->Value = 0x358E8E9D;
            Fingers += Authorized;
            Authorized = FALSE;
            break;
        case 0x0B03:
            Order->Result = Identifying ? -211 : Poor ? QFP_RESULT_POOR_IMAGE : 0;
            Order->Value = Fingers && !Order->Result ? 0x358E8E9D : 0;
            Identifying = !Identifying;
            break;
        case 0x0B04:
            HOST_CHECK(Identifying);
            Identifying = FALSE;
            Order->Value = Fingers && !Poor;
            break;
        case 0x0B07:
            HOST_CHECK(Order->Value == 5);
            Order->Value = Fingers;
            *(PULONG)Order->Data = 0x358E8E9D;
            break;
        case 0x0302:
            Challenge += 0x1234567890ULL;
            memcpy(Order->Data, &Challenge, 8);
            break;
        case 0x0303:
            Authorized = KeySet && Order->Value == 69 && !memcmp(Order->Data + 1, &Challenge, 8);
            Order->Result = Authorized ? 0 : -201;
            break;
        case 0x0305:
            KeySet = Order->Value == 0x98 && Order->Data[0] == 0x42;
            break;
        case 0x020C:
        {
            PQFP_FILE_REQUEST File = (PQFP_FILE_REQUEST)(Memory + QFP_FILE_OFFSET);

            memset(File, 0, FIELD_OFFSET(QFP_FILE_REQUEST, Data));
            File->Operation = 1;
            strcpy(File->Path, (PCSTR)Order->Data);
            File->Length = DATABASE_BYTES;
            memset(File->Data, 0x66, DATABASE_BYTES);
            Waiting = WaitStore;
            break;
        }
        case 0x020B:
        {
            PQFP_FILE_REQUEST File = (PQFP_FILE_REQUEST)(Memory + QFP_FILE_OFFSET);

            memset(File, 0, FIELD_OFFSET(QFP_FILE_REQUEST, Data));
            strcpy(File->Path, (PCSTR)Order->Data);
            File->Length = DATABASE_BYTES;
            Waiting = WaitLoad;
            break;
        }
        default:
            HOST_CHECK(!"unknown finger order");
    }
}

static VOID Call(PQFP_CLIENT Client, ULONG Function, ULONG Description, const ULONG64 *Registers, PQFP_ANSWER Answer)
{
    static ULONG64 Sent[7];

    HOST_CHECK(!memcmp(Area, Clean, sizeof(Area)));
    memset(Answer, 0, sizeof(*Answer));
    if (Function == 0x32000201)
    {
        HOST_CHECK(Description == 0x83 && !(Registers[1] & 0xFFF) && !(Registers[2] & 0xFFF));
        return;
    }
    if (Function == 0x32000101)
    {
        HOST_CHECK(Description == 3 && Registers[0] == 0x1C00 && Registers[1] == 0x90000 && Registers[2] == 0xA0000000);
        HOST_CHECK(Starts++ == FullSyncs);
        Answer->Error = StartResult;
        Answer->Data = 5;
        return;
    }
    if (Function == 0x30000006)
    {
        HOST_CHECK(Description == 0x8887);
        memcpy(Sent, Registers, 3 * sizeof(ULONG64));
        memcpy(&Sent[3], At(Registers[3]), 4 * sizeof(ULONG64));
        HOST_CHECK(Sent[3] == Sent[1] + Sent[2] && Sent[6] == 32);
        PendingSize = (ULONG)Sent[2];
        memcpy(Pending, At(Sent[1]), PendingSize);
        if (StrayListener)
        {
            Waiting = WaitStray;
            Answer->Result = 1;
            Answer->Data = StrayListener;
            return;
        }
        if (Sent[0] == KEEPER_APP && Pending[0] == 0x1001)
        {
            AskProtectedWrite();
            Waiting = WaitHeader;
            Answer->Result = 1;
            Answer->Data = 0x2000;
            return;
        }
        if (Sent[0] == FINGER_APP)
        {
            RunFinger();
            if (Waiting != Idle)
            {
                Answer->Result = 1;
                Answer->Data = 0x7000;
            }
            return;
        }
    }
    else
    {
        PULONG Message;

        HOST_CHECK(Function == 0x32000203 && Description == 2 && Waiting != Idle);
        if (Waiting == WaitStray)
        {
            StrayFailures += Registers[1] == 0xFFFFFFFF;
            Waiting = Idle;
            return;
        }
        HOST_CHECK(!Registers[1]);
        if (Waiting == WaitHeader)
        {
            Message = (PULONG)(Memory + QFP_PROTECTED_OFFSET);
            HeaderWritten = !Message[1] && Message[2] == 512 && Message[3] == 0x14;
            Refused += !HeaderWritten;
        }
        else
        {
            PQFP_FILE_ANSWER File = (PQFP_FILE_ANSWER)(Memory + QFP_FILE_OFFSET);
            PQFP_ORDER Order = (PQFP_ORDER)(Memory + QFP_SHARED_OFFSET);

            Order->Result = File->Error || File->Count != DATABASE_BYTES ? -206 : 0;
            if (Waiting == WaitLoad)
                HOST_CHECK(File->Data[0] == 0x66 && File->Data[DATABASE_BYTES - 1] == 0x66);
            Waiting = Idle;
            return;
        }
        Waiting = Idle;
    }
    if (Sent[0] == KEEPER_APP)
    {
        ULONG Reply[KEEPER_ANSWER_SIZE / sizeof(ULONG)] = { 0 };

        Reply[0] = (ULONG)RunKeeper(Pending, PendingSize, Reply);
        memcpy(At(Sent[3]), Reply, sizeof(Reply));
    }
}

static VOID Sync(PQFP_CLIENT Client, PVOID Address, ULONG Length)
{
    SIZE_T Line = ((PUCHAR)Address - Area) & ~(SIZE_T)(LINE - 1);

    HOST_CHECK((PUCHAR)Address >= Area && (PUCHAR)Address + Length <= Area + QFP_AREA_SIZE);
    for (; Line < (SIZE_T)((PUCHAR)Address - Area) + Length; Line += LINE)
    {
        if (memcmp(Area + Line, Clean + Line, LINE))
            memcpy(Memory + Line, Area + Line, LINE);
        else
            memcpy(Area + Line, Memory + Line, LINE);
        memcpy(Clean + Line, Area + Line, LINE);
    }
}

static VOID SyncAll(PQFP_CLIENT Client)
{
    HOST_CHECK(Client == &Sensor.Client);
    ++FullSyncs;
}

static VOID Reset(VOID)
{
    Identifying = Poor = FALSE;
    memset(Area, 0, sizeof(Area));
    memset(Memory, 0xCC, sizeof(Memory));
    memset(Clean, 0xCC, sizeof(Clean));
    memset(&Sensor, 0, sizeof(Sensor));
    memset(Secret, 0x5A, sizeof(Secret));
    Sensor.Client.Area = Area;
    Sensor.Client.AreaPhysical = PHYSICAL;
    Sensor.Client.Call = Call;
    Sensor.Client.Sync = Sync;
    Sensor.Client.SyncAll = SyncAll;
    Sensor.Client.Protected = Protected;
    Sensor.Client.Database = Database;
    Sensor.Keeper = KEEPER_APP;
    Sensor.Finger = FINGER_APP;
    HOST_CHECK(QfpRegisterListeners(&Sensor.Client) == STATUS_SUCCESS);
    Waiting = Idle;
    Agreed = KeySet = Authorized = HeaderWritten = BreakVerify = FALSE;
    Fingers = Writes = Refused = Deleted = StrayFailures = StrayListener = 0;
}

static VOID TestFrames(VOID)
{
    static UCHAR Frames[3 * QFP_FRAME_SIZE];
    USHORT Type;

    for (Type = 0; Type < 8; ++Type)
    {
        MakeFrame(Frames, Type, 0x68, 2);
        MakeFrame(Frames + QFP_FRAME_SIZE, Type, 0x68, 2);
        HOST_CHECK(QcomProtectedMayPass(Frames, 1, TRUE) == (Type == 2 || Type == 4));
        HOST_CHECK(QcomProtectedMayPass(Frames, 1, FALSE) == (Type == 2 || Type == 4));
        HOST_CHECK(QcomProtectedMayPass(Frames, 2, TRUE) == (Type == 3));
        HOST_CHECK(!QcomProtectedMayPass(Frames, 2, FALSE));
    }
    HOST_CHECK(!QcomProtectedMayPass(Frames, 0, TRUE));

    static const struct { USHORT First, Second, Blocks; BOOLEAN Passes; } Cases[] =
    {
        { 0x68, 0x68, 2, TRUE }, { 0x6A, 0x6A, 2, TRUE }, { 0x96, 0x96, 2, TRUE }, { 0x97, 0x97, 2, FALSE },
        { 0x67, 0x67, 2, FALSE }, { 0x00, 0x00, 2, FALSE }, { 0x68, 0x00, 2, FALSE }, { 0x68, 0x68, 3, FALSE },
        { 0xFFFF, 0xFFFF, 2, FALSE },
    };
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(Cases); ++Index)
    {
        MakeFrame(Frames, 3, Cases[Index].First, Cases[Index].Blocks);
        MakeFrame(Frames + QFP_FRAME_SIZE, 3, Cases[Index].Second, Cases[Index].Blocks);
        HOST_CHECK(QcomProtectedMayPass(Frames, 2, TRUE) == Cases[Index].Passes);
    }
    MakeFrame(Frames, 3, 0x68, 2);
    MakeFrame(Frames + QFP_FRAME_SIZE, 1, 0x68, 2);
    HOST_CHECK(!QcomProtectedMayPass(Frames, 2, TRUE));
}

static VOID TestEnroll(VOID)
{
    ULONG Templates[QFP_TEMPLATE_LIMIT], Count, Template, Remaining;
    BOOLEAN Changed;
    LONG Result;

    Reset();
    HOST_CHECK(QfpFingerStart(&Sensor) == STATUS_SUCCESS);
    HOST_CHECK(QfpKeeperStart(&Sensor) == STATUS_SUCCESS);
    HOST_CHECK(KeySet);
    HOST_CHECK(QfpFingerLoad(&Sensor) == STATUS_SUCCESS);

    HOST_CHECK(QfpFingerBeginEnroll(&Sensor) == STATUS_SUCCESS);
    HOST_CHECK(QfpFingerEnrollImage(&Sensor, &Result, &Remaining) == STATUS_SUCCESS && Result == 0x10F && Remaining == 7);
    HOST_CHECK(!NT_SUCCESS(QfpFingerEndEnroll(&Sensor, &Template)) && !Template);

    HOST_CHECK(QfpKeeperAuthorizeEnroll(&Sensor, Secret) == STATUS_SUCCESS);
    HOST_CHECK(Writes == 1 && Deleted == 1 && !Sensor.Client.AllowProtectedWrites);
    HOST_CHECK(QfpFingerEndEnroll(&Sensor, &Template) == STATUS_SUCCESS && Template == 0x358E8E9D);

    HOST_CHECK(QfpFingerStore(&Sensor) == STATUS_SUCCESS);
    HOST_CHECK(Sensor.Client.DatabaseChanged && Sensor.Client.DatabaseSize == DATABASE_BYTES);
    HOST_CHECK(QfpFingerLoad(&Sensor) == STATUS_SUCCESS);
    HOST_CHECK(QfpFingerList(&Sensor, Templates, &Count) == STATUS_SUCCESS && Count == 1 && Templates[0] == 0x358E8E9D);
    HOST_CHECK(QfpFingerIdentify(&Sensor, &Result, &Template, &Changed) == STATUS_SUCCESS && !Result);
    HOST_CHECK(Template == 0x358E8E9D && Changed);
    Poor = TRUE;
    HOST_CHECK(QfpFingerIdentify(&Sensor, &Result, &Template, &Changed) == STATUS_SUCCESS && Result == QFP_RESULT_POOR_IMAGE);
    HOST_CHECK(!Template && !Changed);
    Poor = FALSE;
    Fingers = 0;
    HOST_CHECK(QfpFingerIdentify(&Sensor, &Result, &Template, &Changed) == STATUS_SUCCESS && !Result && !Template && !Changed);
    Fingers = 1;
    HOST_CHECK(QfpFingerIdentify(&Sensor, &Result, &Template, &Changed) == STATUS_SUCCESS && Template == 0x358E8E9D);
}

static VOID TestFailures(VOID)
{
    PULONG Plain = (PULONG)(Area + QFP_PLAIN_FILE_OFFSET);
    PQFP_FILE_REQUEST File = (PQFP_FILE_REQUEST)(Area + QFP_FILE_OFFSET);
    ULONG Answer[KEEPER_ANSWER_SIZE / sizeof(ULONG)];
    static const ULONG Enroll[16] = { 0x1001, 0x4C4E, 0, 0, 0, 0, 0x20, 32 };
    LONG Result;

    Reset();
    HOST_CHECK(!NT_SUCCESS(QfpKeeperSend(&Sensor, Enroll, sizeof(Enroll), Answer)));
    HOST_CHECK(Refused == 1 && !Writes);

    Reset();
    HOST_CHECK(QfpKeeperStart(&Sensor) == STATUS_SUCCESS);
    BreakVerify = TRUE;
    HOST_CHECK(!NT_SUCCESS(QfpKeeperAuthorizeEnroll(&Sensor, Secret)));
    HOST_CHECK(Deleted == 1 && !Authorized && !Sensor.Client.AllowProtectedWrites);

    Reset();
    StrayListener = 0x9000;
    HOST_CHECK(QfpFingerStep(&Sensor, QfpSleep, &Result) == STATUS_SUCCESS);
    HOST_CHECK(StrayFailures == 1);

    Reset();
    Sensor.Client.DatabaseSize = 100;
    Plain[0] = 0x202;
    strcpy((PSTR)&Plain[1], "/data/vendor/libernt/other");
    HOST_CHECK(QfpServe(&Sensor.Client, 10) && Plain[1] == (ULONG)-1);
    strcpy((PSTR)&Plain[1], QFP_DATABASE_PATH);
    HOST_CHECK(QfpServe(&Sensor.Client, 10) && Plain[1] == 3);
    Plain[0] = 0x20A; Plain[2] = 0; Plain[3] = 2;
    HOST_CHECK(QfpServe(&Sensor.Client, 10) && Plain[1] == 100);

    File->Operation = 1;
    strcpy(File->Path, "/data/vendor/libernt/other");
    File->Length = 16;
    HOST_CHECK(QfpServe(&Sensor.Client, 0x7000) && ((PQFP_FILE_ANSWER)File)->Error == 13 && !Sensor.Client.DatabaseChanged);
    memset(File, 0, sizeof(*File));
    File->Operation = 1;
    strcpy(File->Path, QFP_DATABASE_PATH);
    File->Length = QFP_DATABASE_LIMIT + 1;
    HOST_CHECK(QfpServe(&Sensor.Client, 0x7000) && ((PQFP_FILE_ANSWER)File)->Error == 28 && Sensor.Client.DatabaseSize == 100);
}

static BOOLEAN Wait(PQFP_SENSOR Waiting, QFP_WAIT Kind)
{
    HOST_CHECK(Waiting == &Sensor && (Kind == QfpWaitForLine || Kind == QfpWaitShortly));
    return ++Waits != StopAt;
}

static NTSTATUS Touch(ULONG StillThere, ULONG TooFast, ULONG Stop, PLONG Result)
{
    Lost = StillThere;
    Quick = TooFast;
    StopAt = Stop;
    Captures = Sleeps = Waits = 0;
    return QfpCapture(&Sensor, Wait, Result);
}

static VOID TestCapture(VOID)
{
    LONG Result;

    Reset();
    HOST_CHECK(Touch(0, 0, 0, &Result) == STATUS_SUCCESS && !Result && Captures == 1 && Waits == 2 && !Sleeps);
    HOST_CHECK(Touch(3, 0, 0, &Result) == STATUS_SUCCESS && !Result && Captures == 1 && Waits == 8);
    HOST_CHECK(Touch(0, 2, 0, &Result) == STATUS_SUCCESS && !Result && Captures == 3);
    HOST_CHECK(Touch(0, 9, 0, &Result) == STATUS_SUCCESS && Result == QFP_RESULT_TOO_FAST && Captures == 4);
    HOST_CHECK(Touch(0, 0, 1, &Result) == STATUS_CANCELLED && !Captures && Sleeps == 1);
    HOST_CHECK(Touch(0, 0, 2, &Result) == STATUS_CANCELLED && !Captures && Sleeps == 1);
    HOST_CHECK(Touch(1, 0, 2, &Result) == STATUS_CANCELLED && !Captures && Sleeps == 1);
}

static VOID TestStart(VOID)
{
    ULONG Application;

    Reset();
    HOST_CHECK(QfpStartApplication(&Sensor.Client, 0xA0000000, 0x1C00, 0x90000, &Application) == STATUS_SUCCESS && Application == 5);
    HOST_CHECK(Starts == 1 && FullSyncs == 1);
    StartResult = (ULONG64)-1;
    HOST_CHECK(!NT_SUCCESS(QfpStartApplication(&Sensor.Client, 0xA0000000, 0x1C00, 0x90000, &Application)) && !Application);
    HOST_CHECK(Starts == 2 && FullSyncs == 2);
}

int main(void)
{
    TestStart();
    TestCapture();
    TestFrames();
    TestEnroll();
    TestFailures();
    return HOST_CHECK_DONE();
}
