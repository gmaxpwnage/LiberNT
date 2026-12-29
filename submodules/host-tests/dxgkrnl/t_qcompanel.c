/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Panel brightness against a model of the Snapdragon 670 display serial interface and the panel behind it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>

static ULONG ModelRead(volatile ULONG *Register);
static VOID ModelWrite(volatile ULONG *Register, ULONG Value);
#define READ_REGISTER_ULONG(r) ModelRead(r)
#define WRITE_REGISTER_ULONG(r, v) ModelWrite(r, v)
#include "drivers/directx/qcomdpu/panel.c"
#include <hostrt.h>

#define MODEL_SIZE 0x400
#define MODEL_MASKS 0x02220202u
#define MODEL_EVENTS 0x01110101u
#define COMMAND_PHYSICAL 0x9A031000u

static ULONG Registers[MODEL_SIZE / sizeof(ULONG)];
static ULONG CommandPage[PAGE_SIZE / sizeof(ULONG)];
static ULONG PanelValue, AnswerSize, AnswerType, Writes, Commands, Maps, Unmaps, Allocations, Frees;
static BOOLEAN HaveInterface, HavePanel, HaveMemory, Dead, Mute, Busy;
static FDT_DRIVER_TREE Tree;

static ULONG
ModelRead(volatile ULONG *Register)
{
    ULONG Offset = (ULONG)((PUCHAR)Register - (PUCHAR)Registers);

    HOST_CHECK(Offset < MODEL_SIZE && Maps == Unmaps + 1);
    if (Offset == DSI_STATUS)
        return Busy ? DSI_STATUS_DMA_BUSY : 0;
    return Registers[Offset / sizeof(ULONG)];
}

static VOID
RunCommand(VOID)
{
    PUCHAR Bytes = (PUCHAR)CommandPage;

    Commands++;
    HOST_CHECK(Registers[DSI_DMA_ADDRESS / 4] == COMMAND_PHYSICAL);
    HOST_CHECK_MSG((Registers[DSI_TRIGGER_CONTROL / 4] & 0x1007) == 0x1004, "a command waits for the end of the frame");
    HOST_CHECK_MSG((Registers[DSI_DMA_CONTROL / 4] & 0x14000000) == 0x14000000, "commands come from memory in low power mode");
    HOST_CHECK_MSG(Bytes[3] & 0x80, "each command is the last one of its transfer");
    if (Dead)
        return;
    switch (Bytes[2])
    {
        case 0x39:
            HOST_CHECK(Bytes[3] == 0xC0 && Registers[DSI_DMA_LENGTH / 4] == 8);
            HOST_CHECK(Bytes[0] == 3 && Bytes[1] == 0 && Bytes[4] == 0x51 && Bytes[7] == 0xFF);
            PanelValue = Bytes[5] << 8 | Bytes[6];
            Writes++;
            break;

        case 0x37:
            HOST_CHECK(Bytes[3] == 0x80 && Registers[DSI_DMA_LENGTH / 4] == 4);
            AnswerSize = Bytes[0] | Bytes[1] << 8;
            break;

        case 0x06:
            HOST_CHECK(Bytes[3] == 0xA0 && Registers[DSI_DMA_LENGTH / 4] == 4);
            HOST_CHECK(Bytes[0] == 0x52 && AnswerSize == 2);
            if (!Mute)
            {
                Registers[DSI_ANSWER / 4] = AnswerType << 24 | PanelValue << 8 | 0x15;
                Registers[DSI_INTERRUPT / 4] |= DSI_INTERRUPT_ANSWERED;
            }
            break;

        default:
            HostFail("unknown command type %x", Bytes[2]);
    }
    Registers[DSI_INTERRUPT / 4] |= DSI_INTERRUPT_DMA_DONE;
}

static VOID
ModelWrite(volatile ULONG *Register, ULONG Value)
{
    ULONG Offset = (ULONG)((PUCHAR)Register - (PUCHAR)Registers);

    HOST_CHECK(Offset < MODEL_SIZE && Maps == Unmaps + 1);
    switch (Offset)
    {
        case DSI_INTERRUPT:
            HOST_CHECK_MSG((Value & MODEL_MASKS) == (Registers[Offset / 4] & MODEL_MASKS), "interrupt masks stay as they are");
            Registers[Offset / 4] = (Value & MODEL_MASKS) | (Registers[Offset / 4] & MODEL_EVENTS & ~Value);
            break;

        case DSI_TRIGGER_DMA:
            HOST_CHECK_MSG(!Busy, "no command is started while one runs");
            HOST_CHECK_MSG(!(Registers[DSI_INTERRUPT / 4] & DSI_INTERRUPT_DMA_DONE), "an old completion is cleared first");
            RunCommand();
            break;

        case DSI_DMA_CONTROL:
        case DSI_DMA_ADDRESS:
        case DSI_DMA_LENGTH:
        case DSI_TRIGGER_CONTROL:
            Registers[Offset / 4] = Value;
            break;

        default:
            HostFail("unexpected write to %x", Offset);
    }
}

ULONG NTAPI
FdtDriverFindChild(PFDT_DRIVER_TREE FromTree, ULONG Node, PCSTR Compatible)
{
    HOST_CHECK(FromTree == &Tree);
    if (Node == 1 && !strcmp(Compatible, "qcom,sdm670-dsi-ctrl"))
        return HaveInterface ? 2 : FDT_NO_NODE;
    if (Node == 2 && !strcmp(Compatible, "samsung,s6e3fa7-ams559nk06"))
        return HavePanel ? 3 : FDT_NO_NODE;
    HostFail("unexpected search for %s", Compatible);
}

PUCHAR NTAPI
FdtDriverMapReg(PFDT_DRIVER_TREE FromTree, ULONG Node, ULONG Index, PULONG64 Physical, PULONG Size)
{
    HOST_CHECK(FromTree == &Tree && Node == 2 && Index == 0);
    Maps++;
    *Size = MODEL_SIZE;
    return (PUCHAR)Registers;
}

VOID NTAPI
MmUnmapIoSpace(PVOID Mapping, SIZE_T Size)
{
    HOST_CHECK(Mapping == Registers && Size == MODEL_SIZE);
    HOST_CHECK(KeGetCurrentIrql() == PASSIVE_LEVEL);
    Unmaps++;
}

PVOID NTAPI
MmAllocateContiguousMemorySpecifyCache(SIZE_T Size, PHYSICAL_ADDRESS Low, PHYSICAL_ADDRESS High, PHYSICAL_ADDRESS Boundary, MEMORY_CACHING_TYPE Cache)
{
    HOST_CHECK(Size == PAGE_SIZE && Cache == MmNonCached);
    HOST_CHECK_MSG(High.QuadPart <= 0xFFFFFFFFLL, "the interface reaches 4 GB");
    if (!HaveMemory)
        return NULL;
    Allocations++;
    return CommandPage;
}

VOID NTAPI
MmFreeContiguousMemorySpecifyCache(PVOID Address, SIZE_T Size, MEMORY_CACHING_TYPE Cache)
{
    HOST_CHECK(Address == CommandPage && Size == PAGE_SIZE && Cache == MmNonCached);
    HOST_CHECK(KeGetCurrentIrql() == PASSIVE_LEVEL);
    Frees++;
}

PHYSICAL_ADDRESS NTAPI
MmGetPhysicalAddress(PVOID Address)
{
    PHYSICAL_ADDRESS Physical;

    HOST_CHECK(Address == CommandPage);
    Physical.QuadPart = COMMAND_PHYSICAL;
    return Physical;
}

static VOID
Reset(VOID)
{
    RtlZeroMemory(Registers, sizeof(Registers));
    Registers[DSI_VERSION / 4] = 0x20020001;
    Registers[DSI_CONTROL / 4] = 0x000001F5;
    Registers[DSI_DMA_CONTROL / 4] = 0x14000000;
    Registers[DSI_TRIGGER_CONTROL / 4] = 4;
    Registers[DSI_INTERRUPT / 4] = 0x00000301;
    PanelValue = 0x187;
    AnswerType = 0x22;
    AnswerSize = Writes = Commands = Maps = Unmaps = Allocations = Frees = 0;
    HaveInterface = HavePanel = HaveMemory = TRUE;
    Dead = Mute = Busy = FALSE;
    Tree.Node = 1;
}

static NTSTATUS
Query(PQCOM_PANEL Panel, const GUID *Type, USHORT Version, PVOID Interface, USHORT Size)
{
    QUERY_INTERFACE Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.InterfaceType = Type;
    Request.Version = Version;
    Request.Size = Size;
    Request.Interface = Interface;
    return QcomPanelQueryInterface(Panel, &Request);
}

static VOID
CheckReleased(VOID)
{
    HOST_CHECK(Maps == Unmaps);
    HOST_CHECK(Allocations == Frees);
}

static VOID
TestLevels(VOID)
{
    DXGK_BRIGHTNESS_INTERFACE_2 Interface;
    PQCOM_PANEL Panel;
    UCHAR Levels[256], Count, Level;
    ULONG Index;

    Reset();
    Panel = QcomPanelOpen(&Tree);
    HOST_CHECK(Panel != NULL);
    HOST_CHECK_MSG(Writes == 0, "starting leaves the brightness alone");
    HOST_CHECK(Query(Panel, &QcomPanelGuidBrightness2, 2, &Interface, sizeof(Interface)) == STATUS_SUCCESS);
    HOST_CHECK(Interface.Size == sizeof(Interface) && Interface.Version == 2);
    HOST_CHECK(Interface.GetBrightness(Interface.Context, &Level) == STATUS_SUCCESS);
    HOST_CHECK_MSG(Level == 78, "the boot loader's 391 is nearest to level 78, not %u", Level);

    HOST_CHECK(Interface.GetPossibleBrightness(Interface.Context, 100, &Count, Levels) == STATUS_BUFFER_TOO_SMALL);
    HOST_CHECK(Interface.GetPossibleBrightness(Interface.Context, sizeof(Levels), &Count, Levels) == STATUS_SUCCESS);
    HOST_CHECK(Count == 101);
    for (Index = 0; Index < Count; Index++)
    {
        ULONG Before = PanelValue;

        HOST_CHECK(Levels[Index] == Index);
        HOST_CHECK(Interface.SetBrightness(Interface.Context, Levels[Index]) == STATUS_SUCCESS);
        HOST_CHECK(Interface.GetBrightness(Interface.Context, &Level) == STATUS_SUCCESS && Level == Index);
        HOST_CHECK_MSG(Index == 0 || PanelValue >= Before, "level %u is darker than the one below", Index);
        HOST_CHECK(PanelValue <= 1023);
    }
    HOST_CHECK_MSG(PanelValue == 1023, "100 %% is all the panel has");
    HOST_CHECK(Interface.SetBrightness(Interface.Context, 0) == STATUS_SUCCESS);
    HOST_CHECK_MSG(PanelValue * 420 / 1023 >= 4 && PanelValue != 0, "0 %% stays readable");
    Index = Writes;
    HOST_CHECK(Interface.SetBrightness(Interface.Context, 101) == STATUS_INVALID_PARAMETER && Writes == Index);
    Interface.InterfaceDereference(Interface.Context);
    QcomPanelClose(Panel);
    CheckReleased();
}

static VOID
TestTimeout(VOID)
{
    DXGK_BRIGHTNESS_INTERFACE Interface;
    PQCOM_PANEL Panel;
    UCHAR Level;

    Reset();
    Panel = QcomPanelOpen(&Tree);
    HOST_CHECK(Query(Panel, &QcomPanelGuidBrightness, 1, &Interface, sizeof(Interface)) == STATUS_SUCCESS);
    HOST_CHECK(Interface.SetBrightness(Interface.Context, 40) == STATUS_SUCCESS);
    Dead = TRUE;
    HOST_CHECK(Interface.SetBrightness(Interface.Context, 60) == STATUS_IO_TIMEOUT);
    HOST_CHECK(Interface.GetBrightness(Interface.Context, &Level) == STATUS_SUCCESS);
    HOST_CHECK_MSG(Level == 40, "a failed change keeps the level");
    Dead = FALSE;
    Busy = TRUE;
    Commands = 0;
    HOST_CHECK(Interface.SetBrightness(Interface.Context, 60) == STATUS_DEVICE_BUSY && Commands == 0);
    Busy = FALSE;
    HOST_CHECK_MSG(Interface.SetBrightness(Interface.Context, 60) == STATUS_SUCCESS, "the next change works again");
    Interface.InterfaceDereference(Interface.Context);
    QcomPanelClose(Panel);
    CheckReleased();
}

static VOID
TestNotOffered(VOID)
{
    Reset();
    HaveInterface = FALSE;
    HOST_CHECK(QcomPanelOpen(&Tree) == NULL && Maps == 0);
    Reset();
    HavePanel = FALSE;
    HOST_CHECK_MSG(QcomPanelOpen(&Tree) == NULL && Maps == 0, "another panel gets no commands");
    Reset();
    HaveMemory = FALSE;
    HOST_CHECK(QcomPanelOpen(&Tree) == NULL && Commands == 0);
    CheckReleased();
    Reset();
    Registers[DSI_CONTROL / 4] = 0;
    HOST_CHECK(QcomPanelOpen(&Tree) == NULL && Commands == 0);
    CheckReleased();
    Reset();
    Registers[DSI_CONTROL / 4] = 3;
    HOST_CHECK_MSG(QcomPanelOpen(&Tree) == NULL && Commands == 0, "a video mode panel is left alone");
    CheckReleased();
    Reset();
    Mute = TRUE;
    HOST_CHECK(QcomPanelOpen(&Tree) == NULL && Writes == 0);
    CheckReleased();
    Reset();
    AnswerType = 0x02;
    HOST_CHECK_MSG(QcomPanelOpen(&Tree) == NULL, "an error report is no brightness");
    CheckReleased();
}

static VOID
TestLifetime(VOID)
{
    static const GUID Other = { 0x11111111, 0x2222, 0x3333, { 4, 5, 6, 7, 8, 9, 10, 11 } };
    DXGK_BRIGHTNESS_INTERFACE_2 Interface;
    PQCOM_PANEL Panel;

    Reset();
    Panel = QcomPanelOpen(&Tree);
    HOST_CHECK(Query(Panel, &Other, 2, &Interface, sizeof(Interface)) == STATUS_NOT_SUPPORTED);
    HOST_CHECK(Query(Panel, &QcomPanelGuidBrightness2, 1, &Interface, sizeof(Interface)) == STATUS_NOT_SUPPORTED);
    HOST_CHECK(Query(Panel, &QcomPanelGuidBrightness2, 2, &Interface, sizeof(Interface) - 1) == STATUS_BUFFER_TOO_SMALL);
    HOST_CHECK_MSG(Panel->References == 1, "a refused query keeps no reference");
    HOST_CHECK(Query(Panel, &QcomPanelGuidBrightness2, 2, &Interface, sizeof(Interface)) == STATUS_SUCCESS);
    QcomPanelClose(Panel);
    CheckReleased();
    Commands = 0;
    HOST_CHECK_MSG(Interface.SetBrightness(Interface.Context, 50) == STATUS_DEVICE_NOT_READY && Commands == 0,
                   "a stopped display takes no commands");
    Interface.InterfaceDereference(Interface.Context);
}

int
main(void)
{
    TestLevels();
    TestTimeout();
    TestNotOffered();
    TestLifetime();
    return HOST_CHECK_DONE();
}
