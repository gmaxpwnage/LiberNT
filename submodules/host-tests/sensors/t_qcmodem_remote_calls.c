/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The sensors of a Qualcomm phone read their settings through remote calls, which are checked
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/bus/qcmodem/rpc.c"
#include <hostrt.h>

static QCM_LINK Link;
static QCM_RPC Rpc;
static UCHAR Shared[QCM_RPC_MEMORY_SIZE];
static QCM_RPC_MESSAGE Last;
static ULONG Sent;

NTSTATUS QcmLinkQueue(PQCM_LINK Which, ULONG Channel, const VOID *Header, ULONG HeaderLength, const VOID *Data, ULONG Length)
{
    HOST_CHECK(Which == &Link && Channel == QCM_CHANNEL_RPC && HeaderLength == sizeof(Last) && !Data && !Length);
    RtlCopyMemory(&Last, Header, sizeof(Last));
    ++Sent;
    return STATUS_SUCCESS;
}

VOID QcmCopy(PVOID To, const VOID *From, ULONG Length)
{
    RtlCopyMemory(To, From, Length);
}

static UCHAR Request[QCM_RPC_BUFFER_SIZE], Reply[QCM_RPC_BUFFER_SIZE];
static ULONG RequestLength, ReplyLength;

static VOID In(const VOID *Data, ULONG Length)
{
    RtlCopyMemory(Request + RequestLength, &Length, 4);
    RequestLength += 4;
    if (Length)
        RequestLength = (RequestLength + 7) & ~7;
    RtlCopyMemory(Request + RequestLength, Data, Length);
    RequestLength += Length;
}

static VOID Out(ULONG Length)
{
    RtlCopyMemory(Request + RequestLength, &Length, 4);
    RequestLength += 4;
}

static ULONG Call(ULONG Method, ULONG InCount, ULONG OutCount)
{
    ULONG Result = QcmRpcHandle(&Rpc, QCM_RPC_OUR_FILES, QCM_RPC_SCALARS(Method, InCount, OutCount), Request, RequestLength, Reply, &ReplyLength);

    HOST_CHECK(ReplyLength <= sizeof(Reply));
    RequestLength = 0;
    return Result;
}

static ULONG Open(PCSTR Path, PCSTR Mode)
{
    ULONG Lengths[2] = { (ULONG)strlen(Path) + 1, (ULONG)strlen(Mode) + 1 }, Result;

    In(Lengths, sizeof(Lengths));
    In(Path, Lengths[0]);
    In(Mode, Lengths[1]);
    Out(4);
    Result = Call(QCM_RPC_FILES_OPEN, 3, 1);
    return Result ? 0 : *(ULONG *)(Reply + 8);
}

static ULONG Read(ULONG File, ULONG Length)
{
    ULONG Values[2] = { File, Length };

    In(Values, sizeof(Values));
    Out(8);
    Out(Length);
    return Call(QCM_RPC_FILES_READ, 1, 2);
}

static VOID AnswerLast(ULONG Result)
{
    ULONG Message[3] = { (Rpc.Number & 0xff) << 4, 0, Result };

    QcmRpcReceive(&Link, Message, sizeof(Message));
}

static VOID TestStart(VOID)
{
    ULONG Opened[2] = { 0x55, 0 };

    QcmRpcPoll(&Link, 0);
    HOST_CHECK(!Sent);
    Link.Channels[QCM_CHANNEL_RPC].Remote = 7;
    Link.Sensors.Port = 9;
    QcmRpcPoll(&Link, 1000);
    HOST_CHECK(Sent == 1 && Last.Module == QCM_RPC_MODULE_PROGRAMS && !Last.Owner);
    /* The programs are not there yet */
    AnswerLast(MAXULONG);
    QcmRpcPoll(&Link, 1050);
    HOST_CHECK(Sent == 1);
    QcmRpcPoll(&Link, 1100);
    HOST_CHECK(Sent == 2 && Last.Module == QCM_RPC_MODULE_PROGRAMS);
    AnswerLast(0);
    HOST_CHECK(Sent == 3 && Last.Module == QCM_RPC_MODULE_MODULES);
    RtlCopyMemory(Shared + QCM_RPC_VALUE(2), Opened, sizeof(Opened));
    AnswerLast(0);
    HOST_CHECK(Sent == 4 && Last.Module == 0x55);
    AnswerLast(0);
    HOST_CHECK(Sent == 5 && Last.Module == QCM_RPC_MODULE_LISTENER && Rpc.Step == QcmRpcListen);
    AnswerLast(0);
    HOST_CHECK(Sent == 6 && Rpc.Step == QcmRpcRunning);
    /* An answer to something else is no reason to do anything */
    QcmRpcReceive(&Link, (ULONG[3]){ ((Rpc.Number + 1) & 0xff) << 4, 0, 0 }, 12);
    HOST_CHECK(Sent == 6);
}

static VOID TestFiles(VOID)
{
    ULONG File, Values[3];

    HOST_CHECK(NT_SUCCESS(QcmRpcAddFile(&Rpc, "registry/power", "abcdef", 6)));
    HOST_CHECK(!Open("/mnt/vendor/persist/sensors/registry/registry/none", "r"));
    HOST_CHECK(!Open("/etc/passwd", "r"));
    File = Open("/mnt/vendor/persist/sensors/registry/registry/power", "r");
    HOST_CHECK(File == 1);
    HOST_CHECK(!Read(File, 4) && *(ULONG *)(Reply + 8) == 4 && !memcmp(Reply + 24, "abcd", 4));
    HOST_CHECK(!Read(File, 100) && *(ULONG *)(Reply + 8) == 2 && *(ULONG *)(Reply + 12) == 1 && !memcmp(Reply + 24, "ef", 3));
    HOST_CHECK(!Read(File, 100) && !*(ULONG *)(Reply + 8));
    HOST_CHECK(Read(2, 4) == QCM_RPC_BAD_PARAMETER && Read(0, 4) == QCM_RPC_BAD_PARAMETER && Read(99, 4) == QCM_RPC_BAD_PARAMETER);

    /* Writing behind the end fills the gap */
    Values[0] = File; Values[1] = 4; Values[2] = 2;
    In(Values, 12);
    HOST_CHECK(!Call(QCM_RPC_FILES_SEEK, 1, 0));
    Values[1] = 2;
    In(Values, 8);
    In("xy", 2);
    Out(8);
    HOST_CHECK(!Call(QCM_RPC_FILES_WRITE, 2, 1) && Rpc.Files[0].Size == 12 && !memcmp(Rpc.Files[0].Data, "abcdef\0\0\0\0xy", 12));
    Values[1] = 0x7fffffff; Values[2] = 0;
    In(Values, 12);
    HOST_CHECK(Call(QCM_RPC_FILES_SEEK, 1, 0) == QCM_RPC_BAD_PARAMETER);
    In(Values, 4);
    HOST_CHECK(!Call(QCM_RPC_FILES_CLOSE, 1, 0) && Read(File, 4) == QCM_RPC_BAD_PARAMETER);
}

/* No request may make the driver read or write outside of its buffers: the test is built to notice that */
static VOID TestBrokenRequests(VOID)
{
    static UCHAR Copy[QCM_RPC_BUFFER_SIZE];
    ULONG Seed = 12345, Round, Length, Index, Method;

    HOST_CHECK(QcmRpcHandle(&Rpc, 1, QCM_RPC_SCALARS(4, 1, 2) | 1, Request, 0, Reply, &ReplyLength) == QCM_RPC_BAD_PARAMETER);
    for (Round = 0; Round < 200000; ++Round)
    {
        PUCHAR Exact;

        Seed = Seed * 1103515245 + 12345;
        Method = (Seed >> 16) & 31;
        Length = (Seed >> 8) & 127;
        for (Index = 0; Index < Length; ++Index)
        {
            Seed = Seed * 1103515245 + 12345;
            Copy[Index] = (Index % 4 || (Seed & 0x100000)) ? 0 : (UCHAR)(Seed >> 24) & 0x1f;
        }
        Exact = malloc(Length + 1);
        RtlCopyMemory(Exact, Copy, Length);
        QcmRpcHandle(&Rpc, Round & 1, QCM_RPC_SCALARS(Method, (Seed >> 20) & 7, (Seed >> 24) & 3), Exact, Length, Reply, &ReplyLength);
        HOST_CHECK(ReplyLength <= sizeof(Reply));
        free(Exact);
    }
}

int main(void)
{
    Link.Rpc = &Rpc;
    Rpc.Memory.Address = Shared;
    Rpc.Memory.Size = sizeof(Shared);
    TestStart();
    TestFiles();
    TestBrokenRequests();
    QcmRpcFreeFiles(&Rpc);
    return HOST_CHECK_DONE();
}
