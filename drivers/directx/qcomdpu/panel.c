/*
 * PROJECT:     LiberNT Qualcomm display driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Brightness of the panel, by commands over the display serial interface
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "softgpu.h"
#include <libernt/drivers/fdtdrv.h>
#include "panel.h"

#define QCOM_PANEL_TAG              'aPcQ'
#define QCOM_PANEL_LEVELS           101
#define QCOM_PANEL_WAITS            100
/* The panel changes its supplies for this long after it was told to sleep or to wake */
#define QCOM_PANEL_SETTLE_MS        120

#define DSI_VERSION                 0x000
#define DSI_VERSION_MAJOR(Version)  ((Version) >> 28)
#define DSI_CONTROL                 0x004
#define DSI_CONTROL_ENABLE          0x00000001
#define DSI_CONTROL_COMMAND_MODE    0x00000004
#define DSI_STATUS                  0x008
#define DSI_STATUS_DMA_BUSY         0x00000002
#define DSI_DMA_CONTROL             0x03C
#define DSI_DMA_LOW_POWER           0x04000000
#define DSI_DMA_FROM_MEMORY         0x10000000
#define DSI_DMA_ADDRESS             0x048
#define DSI_DMA_LENGTH              0x04C
#define DSI_ANSWER                  0x06C
#define DSI_TRIGGER_CONTROL         0x084
#define DSI_TRIGGER_DMA_MASK        0x00000007
#define DSI_TRIGGER_DMA_SOFTWARE    0x00000004
#define DSI_TRIGGER_DMA_AFTER_FRAME 0x00001000
#define DSI_TRIGGER_DMA             0x090
#define DSI_INTERRUPT               0x110
#define DSI_INTERRUPT_DMA_DONE      0x00000001
#define DSI_INTERRUPT_ANSWERED      0x00100000
#define DSI_INTERRUPT_MASKS         0x02220202

/* A command in memory: its two header bytes, its type and flags, then the bytes of a long one filled up with FF */
#define DSI_COMMAND(Type, Low, High, Flags) \
    ((ULONG)(Low) | (ULONG)(High) << 8 | (ULONG)(Type) << 16 | (ULONG)(Flags) << 24)
#define DSI_COMMAND_LAST            0x80
#define DSI_COMMAND_LONG            0x40
#define DSI_COMMAND_ANSWER          0x20
#define DSI_TYPE_SHORT_WRITE        0x05
#define DSI_TYPE_READ               0x06
#define DSI_TYPE_SHORT_WRITE_1      0x15
#define DSI_TYPE_ANSWER_SIZE        0x37
#define DSI_TYPE_LONG_WRITE         0x39
#define DSI_ANSWER_TWO_BYTES        0x22
#define DCS_SLEEP_IN                0x10
#define DCS_SLEEP_OUT               0x11
#define DCS_DISPLAY_OFF             0x28
#define DCS_DISPLAY_ON              0x29
#define DCS_TEAR_ON                 0x35
#define DCS_SET_BRIGHTNESS          0x51
#define DCS_GET_BRIGHTNESS          0x52

struct _QCOM_PANEL
{
    PUCHAR Registers;
    ULONG RegistersSize;
    PULONG Command;
    PHYSICAL_ADDRESS CommandPhysical;
    FAST_MUTEX Lock;
    LONG References;
    BOOLEAN Stopped;
    BOOLEAN Asleep;
    UCHAR Level;
    ULONG64 SettledTime;
};

static const GUID QcomPanelGuidBrightness =
    { 0xFDE5BBA4, 0xB3F9, 0x46FB, { 0xBD, 0xAA, 0x07, 0x28, 0xCE, 0x31, 0x00, 0xB4 } };
static const GUID QcomPanelGuidBrightness2 =
    { 0x148A3C98, 0x0ECD, 0x465A, { 0xB6, 0x34, 0xB0, 0x5F, 0x19, 0x5F, 0x77, 0x39 } };

/* The Samsung S6E3FA7 emits light in proportion to its value, 420 nits at 1023. Every percent makes it brighter by the same
 * factor, as Microsoft asks for, starting at the 5 nits that Windows keeps as its minimum. */
static const USHORT QcomPanelValues[QCOM_PANEL_LEVELS] =
{
    12, 13, 13, 14, 14, 15, 16, 16, 17, 18, 19, 20, 20, 21, 22,
    23, 24, 26, 27, 28, 29, 31, 32, 33, 35, 36, 38, 40, 42, 44,
    46, 48, 50, 52, 54, 57, 59, 62, 65, 68, 71, 74, 78, 81, 85,
    89, 93, 97, 101, 106, 111, 116, 121, 127, 132, 138, 145, 151, 158, 165,
    173, 181, 189, 197, 206, 216, 226, 236, 247, 258, 270, 282, 295, 308, 322,
    337, 352, 368, 385, 402, 420, 440, 460, 480, 502, 525, 549, 574, 600, 627,
    656, 686, 717, 749, 783, 819, 856, 895, 936, 979, 1023
};

static
ULONG
QcomPanelRead(
    _In_ PQCOM_PANEL Panel,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Panel->Registers + Offset));
}

static
VOID
QcomPanelWrite(
    _In_ PQCOM_PANEL Panel,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Panel->Registers + Offset), Value);
}

static
BOOLEAN
QcomPanelWait(
    _In_ PQCOM_PANEL Panel,
    _In_ ULONG Offset,
    _In_ ULONG Mask,
    _In_ ULONG Wanted)
{
    LARGE_INTEGER Delay;
    ULONG Waits;

    Delay.QuadPart = -10000;
    for (Waits = 0; (QcomPanelRead(Panel, Offset) & Mask) != Wanted; ++Waits)
    {
        if (Waits == QCOM_PANEL_WAITS)
            return FALSE;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }
    return TRUE;
}

/* While frames are sent, the interface sends the command between two of them; see QcomPanelHoldForFrames. */
static
NTSTATUS
QcomPanelSend(
    _In_ PQCOM_PANEL Panel,
    _In_ ULONG First,
    _In_ ULONG Second)
{
    const ULONG Flags = First >> 24;
    ULONG Done = DSI_INTERRUPT_DMA_DONE;

    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);
    ASSERT(Flags & DSI_COMMAND_LAST);
    if (!QcomPanelWait(Panel, DSI_STATUS, DSI_STATUS_DMA_BUSY, 0))
        return STATUS_DEVICE_BUSY;
    if (Flags & DSI_COMMAND_ANSWER)
        Done |= DSI_INTERRUPT_ANSWERED;

    Panel->Command[0] = First;
    Panel->Command[1] = Second;
    KeMemoryBarrier();
    QcomPanelWrite(Panel, DSI_INTERRUPT, (QcomPanelRead(Panel, DSI_INTERRUPT) & DSI_INTERRUPT_MASKS) | Done);
    QcomPanelWrite(Panel, DSI_DMA_ADDRESS, Panel->CommandPhysical.LowPart);
    QcomPanelWrite(Panel, DSI_DMA_LENGTH, (Flags & DSI_COMMAND_LONG) ? 2 * sizeof(ULONG) : sizeof(ULONG));
    QcomPanelWrite(Panel, DSI_TRIGGER_DMA, 1);
    return QcomPanelWait(Panel, DSI_INTERRUPT, Done, Done) ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
}

static
NTSTATUS
QcomPanelSetValue(
    _In_ PQCOM_PANEL Panel,
    _In_ ULONG Value)
{
    return QcomPanelSend(Panel,
                         DSI_COMMAND(DSI_TYPE_LONG_WRITE, 3, 0, DSI_COMMAND_LAST | DSI_COMMAND_LONG),
                         DCS_SET_BRIGHTNESS | (Value >> 8) << 8 | (Value & 0xFF) << 16 | 0xFF000000);
}

static
NTSTATUS
QcomPanelTell(
    _In_ PQCOM_PANEL Panel,
    _In_ UCHAR Command)
{
    return QcomPanelSend(Panel, DSI_COMMAND(DSI_TYPE_SHORT_WRITE, Command, 0, DSI_COMMAND_LAST), 0);
}

/* A command that waits for the end of a frame is never sent if there are no frames. */
static
VOID
QcomPanelHoldForFrames(
    _In_ PQCOM_PANEL Panel,
    _In_ BOOLEAN Hold)
{
    ULONG Control = QcomPanelRead(Panel, DSI_TRIGGER_CONTROL);

    QcomPanelWrite(Panel, DSI_TRIGGER_CONTROL,
                   Hold ? Control | DSI_TRIGGER_DMA_AFTER_FRAME : Control & ~DSI_TRIGGER_DMA_AFTER_FRAME);
}

static
VOID
QcomPanelSettle(
    _In_ PQCOM_PANEL Panel)
{
    LARGE_INTEGER Delay;
    ULONG64 Now = KeQueryInterruptTime();

    if (Now >= Panel->SettledTime)
        return;
    Delay.QuadPart = -(LONGLONG)(Panel->SettledTime - Now);
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}

static
NTSTATUS
QcomPanelGetValue(
    _In_ PQCOM_PANEL Panel,
    _Out_ PULONG Value)
{
    ULONG Answer;
    NTSTATUS Status;

    *Value = 0;
    Status = QcomPanelSend(Panel, DSI_COMMAND(DSI_TYPE_ANSWER_SIZE, 2, 0, DSI_COMMAND_LAST), 0);
    if (NT_SUCCESS(Status))
    {
        Status = QcomPanelSend(Panel, DSI_COMMAND(DSI_TYPE_READ, DCS_GET_BRIGHTNESS, 0, DSI_COMMAND_LAST | DSI_COMMAND_ANSWER),
                               0);
    }
    if (!NT_SUCCESS(Status))
        return Status;
    Answer = QcomPanelRead(Panel, DSI_ANSWER);
    if (Answer >> 24 != DSI_ANSWER_TWO_BYTES)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    *Value = (Answer >> 8) & 0xFFFF;
    return STATUS_SUCCESS;
}

static
UCHAR
QcomPanelNearestLevel(
    _In_ ULONG Value)
{
    UCHAR Level;

    for (Level = 0; Level < QCOM_PANEL_LEVELS - 1; ++Level)
    {
        if (Value * 2 <= (ULONG)QcomPanelValues[Level] + QcomPanelValues[Level + 1])
            break;
    }
    return Level;
}

static
VOID
NTAPI
QcomPanelReference(
    _In_ PVOID Context)
{
    PQCOM_PANEL Panel = Context;
    LONG References = InterlockedIncrement(&Panel->References);

    ASSERT(References > 1);
    UNREFERENCED_PARAMETER(References);
}

static
VOID
NTAPI
QcomPanelDereference(
    _In_ PVOID Context)
{
    PQCOM_PANEL Panel = Context;
    LONG References = InterlockedDecrement(&Panel->References);

    ASSERT(References >= 0);
    if (References == 0)
    {
        ASSERT(Panel->Stopped);
        ExFreePoolWithTag(Panel, QCOM_PANEL_TAG);
    }
}

static
NTSTATUS
QcomPanelGetPossibleBrightness(
    _In_ PVOID Context,
    _In_ ULONG BufferSize,
    _Out_ PUCHAR LevelCount,
    _Out_writes_bytes_to_(BufferSize, *LevelCount) PUCHAR BrightnessLevels)
{
    UCHAR Level;

    UNREFERENCED_PARAMETER(Context);
    *LevelCount = 0;
    if (BufferSize < QCOM_PANEL_LEVELS)
        return STATUS_BUFFER_TOO_SMALL;
    for (Level = 0; Level < QCOM_PANEL_LEVELS; ++Level)
        BrightnessLevels[Level] = Level;
    *LevelCount = QCOM_PANEL_LEVELS;
    return STATUS_SUCCESS;
}

static
NTSTATUS
QcomPanelSetBrightness(
    _In_ PVOID Context,
    _In_ UCHAR Brightness)
{
    PQCOM_PANEL Panel = Context;
    NTSTATUS Status;

    if (Brightness >= QCOM_PANEL_LEVELS)
        return STATUS_INVALID_PARAMETER;
    ExAcquireFastMutex(&Panel->Lock);
    if (Panel->Stopped)
        Status = STATUS_DEVICE_NOT_READY;
    else if (Panel->Asleep)
        Status = STATUS_SUCCESS; /* Sent when the panel wakes */
    else
        Status = QcomPanelSetValue(Panel, QcomPanelValues[Brightness]);
    if (NT_SUCCESS(Status))
        Panel->Level = Brightness;
    ExReleaseFastMutex(&Panel->Lock);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomdpu: the panel does not take brightness %u: 0x%08lx\n", Brightness, Status);
    return Status;
}

static
NTSTATUS
QcomPanelGetBrightness(
    _In_ PVOID Context,
    _Out_ PUCHAR Brightness)
{
    PQCOM_PANEL Panel = Context;

    ExAcquireFastMutex(&Panel->Lock);
    ASSERT(Panel->Level < QCOM_PANEL_LEVELS);
    *Brightness = Panel->Level;
    ExReleaseFastMutex(&Panel->Lock);
    return STATUS_SUCCESS;
}

static
NTSTATUS
QcomPanelGetBrightnessCaps(
    _In_ PVOID Context,
    _Out_ DXGK_BRIGHTNESS_CAPS *BrightnessCaps)
{
    UNREFERENCED_PARAMETER(Context);
    BrightnessCaps->Value = 0;
    return STATUS_SUCCESS;
}

static
NTSTATUS
QcomPanelSetBrightnessState(
    _In_ PVOID Context,
    _In_ DXGK_BRIGHTNESS_STATE *BrightnessState)
{
    UNREFERENCED_PARAMETER(Context);
    return BrightnessState->SmoothBrightness ? STATUS_NOT_SUPPORTED : STATUS_SUCCESS;
}

static
NTSTATUS
QcomPanelSetBacklightOptimization(
    _In_ PVOID Context,
    _In_ DXGK_BACKLIGHT_OPTIMIZATION_LEVEL OptimizationLevel)
{
    UNREFERENCED_PARAMETER(Context);
    return OptimizationLevel == DxgkBacklightOptimizationDisable ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
}

static
NTSTATUS
QcomPanelGetBacklightReduction(
    _In_ PVOID Context,
    _Out_ DXGK_BACKLIGHT_INFO *BacklightInfo)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BacklightInfo);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
QcomPanelQueryInterface(
    _In_ PQCOM_PANEL Panel,
    _Inout_ PQUERY_INTERFACE QueryInterface)
{
    DXGK_BRIGHTNESS_INTERFACE_2 Interface;
    USHORT Size;

    if (IsEqualGUID(QueryInterface->InterfaceType, &QcomPanelGuidBrightness2) &&
        QueryInterface->Version == DXGK_BRIGHTNESS_INTERFACE_VERSION_2)
    {
        Size = sizeof(DXGK_BRIGHTNESS_INTERFACE_2);
    }
    else if (IsEqualGUID(QueryInterface->InterfaceType, &QcomPanelGuidBrightness) &&
             QueryInterface->Version == DXGK_BRIGHTNESS_INTERFACE_VERSION_1)
    {
        Size = sizeof(DXGK_BRIGHTNESS_INTERFACE);
    }
    else
    {
        return STATUS_NOT_SUPPORTED;
    }
    if (QueryInterface->Size < Size)
        return STATUS_BUFFER_TOO_SMALL;

    RtlZeroMemory(&Interface, sizeof(Interface));
    Interface.Size = Size;
    Interface.Version = QueryInterface->Version;
    Interface.Context = Panel;
    Interface.InterfaceReference = QcomPanelReference;
    Interface.InterfaceDereference = QcomPanelDereference;
    Interface.GetPossibleBrightness = QcomPanelGetPossibleBrightness;
    Interface.SetBrightness = QcomPanelSetBrightness;
    Interface.GetBrightness = QcomPanelGetBrightness;
    Interface.GetBrightnessCaps = QcomPanelGetBrightnessCaps;
    Interface.SetBrightnessState = QcomPanelSetBrightnessState;
    Interface.SetBacklightOptimization = QcomPanelSetBacklightOptimization;
    Interface.GetBacklightReduction = QcomPanelGetBacklightReduction;
    QcomPanelReference(Panel);
    RtlCopyMemory(QueryInterface->Interface, &Interface, Size);
    return STATUS_SUCCESS;
}

NTSTATUS
QcomPanelBlank(
    _In_ PQCOM_PANEL Panel)
{
    NTSTATUS Status;

    ExAcquireFastMutex(&Panel->Lock);
    ASSERT(!Panel->Stopped && !Panel->Asleep);
    Status = QcomPanelTell(Panel, DCS_DISPLAY_OFF);
    ExReleaseFastMutex(&Panel->Lock);
    return Status;
}

NTSTATUS
QcomPanelSleep(
    _In_ PQCOM_PANEL Panel)
{
    NTSTATUS Status;

    ExAcquireFastMutex(&Panel->Lock);
    ASSERT(!Panel->Stopped && !Panel->Asleep);
    QcomPanelSettle(Panel);
    QcomPanelHoldForFrames(Panel, FALSE);
    Panel->Asleep = TRUE;
    Status = QcomPanelTell(Panel, DCS_SLEEP_IN);
    Panel->SettledTime = KeQueryInterruptTime() + QCOM_PANEL_SETTLE_MS * 10000ULL;
    ExReleaseFastMutex(&Panel->Lock);
    return Status;
}

NTSTATUS
QcomPanelWake(
    _In_ PQCOM_PANEL Panel)
{
    NTSTATUS Status;

    ExAcquireFastMutex(&Panel->Lock);
    ASSERT(!Panel->Stopped && Panel->Asleep);
    QcomPanelSettle(Panel);
    Status = QcomPanelTell(Panel, DCS_SLEEP_OUT);
    Panel->SettledTime = KeQueryInterruptTime() + QCOM_PANEL_SETTLE_MS * 10000ULL;
    ExReleaseFastMutex(&Panel->Lock);
    return Status;
}

NTSTATUS
QcomPanelUnblank(
    _In_ PQCOM_PANEL Panel)
{
    NTSTATUS Status, BrightnessStatus;

    ExAcquireFastMutex(&Panel->Lock);
    ASSERT(!Panel->Stopped && Panel->Asleep);
    QcomPanelSettle(Panel);
    Status = QcomPanelSend(Panel, DSI_COMMAND(DSI_TYPE_SHORT_WRITE_1, DCS_TEAR_ON, 0, DSI_COMMAND_LAST), 0);
    BrightnessStatus = QcomPanelSetValue(Panel, QcomPanelValues[Panel->Level]);
    if (NT_SUCCESS(Status))
        Status = BrightnessStatus;
    /* A panel that shows a picture at the wrong brightness is better than one that shows none */
    if (!NT_SUCCESS(QcomPanelTell(Panel, DCS_DISPLAY_ON)))
        Status = STATUS_IO_DEVICE_ERROR;
    QcomPanelHoldForFrames(Panel, TRUE);
    Panel->Asleep = FALSE;
    ExReleaseFastMutex(&Panel->Lock);
    return Status;
}

static
VOID
QcomPanelRelease(
    _Inout_ PQCOM_PANEL Panel)
{
    if (Panel->Command)
        MmFreeContiguousMemorySpecifyCache(Panel->Command, PAGE_SIZE, MmNonCached);
    Panel->Command = NULL;
    if (Panel->Registers)
        MmUnmapIoSpace(Panel->Registers, Panel->RegistersSize);
    Panel->Registers = NULL;
}

static
NTSTATUS
QcomPanelStart(
    _Inout_ PQCOM_PANEL Panel)
{
    PHYSICAL_ADDRESS Low, High, Boundary;
    ULONG Control, Value;
    NTSTATUS Status;

    /* Older versions cannot hold a command back until a frame ends. */
    Control = QcomPanelRead(Panel, DSI_CONTROL);
    if (DSI_VERSION_MAJOR(QcomPanelRead(Panel, DSI_VERSION)) < 2 || !(Control & DSI_CONTROL_ENABLE) ||
        !(Control & DSI_CONTROL_COMMAND_MODE))
    {
        return STATUS_NOT_SUPPORTED;
    }

    Low.QuadPart = 0;
    High.QuadPart = 0xFFFFFFFFLL;
    Boundary.QuadPart = 0;
    Panel->Command = MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, Low, High, Boundary, MmNonCached);
    if (!Panel->Command)
        return STATUS_INSUFFICIENT_RESOURCES;
    Panel->CommandPhysical = MmGetPhysicalAddress(Panel->Command);

    QcomPanelWrite(Panel, DSI_DMA_CONTROL,
                   QcomPanelRead(Panel, DSI_DMA_CONTROL) | DSI_DMA_FROM_MEMORY | DSI_DMA_LOW_POWER);
    QcomPanelWrite(Panel, DSI_TRIGGER_CONTROL,
                   (QcomPanelRead(Panel, DSI_TRIGGER_CONTROL) & ~DSI_TRIGGER_DMA_MASK) | DSI_TRIGGER_DMA_SOFTWARE |
                       DSI_TRIGGER_DMA_AFTER_FRAME);

    Status = QcomPanelGetValue(Panel, &Value);
    if (NT_SUCCESS(Status))
    {
        Panel->Level = QcomPanelNearestLevel(Value);
        DPRINT1("qcomdpu: panel brightness %lu of %u, %u%%\n", Value, QcomPanelValues[QCOM_PANEL_LEVELS - 1], Panel->Level);
    }
    return Status;
}

PQCOM_PANEL
QcomPanelOpen(
    _In_ PFDT_DRIVER_TREE Tree)
{
    ULONG Node = FdtDriverFindChild(Tree, Tree->Node, "qcom,sdm670-dsi-ctrl");
    PQCOM_PANEL Panel;
    NTSTATUS Status;

    if (Node == FDT_NO_NODE || FdtDriverFindChild(Tree, Node, "samsung,s6e3fa7-ams559nk06") == FDT_NO_NODE)
        return NULL;
    Panel = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Panel), QCOM_PANEL_TAG);
    if (!Panel)
        return NULL;
    ExInitializeFastMutex(&Panel->Lock);
    Panel->References = 1;

    Panel->Registers = FdtDriverMapReg(Tree, Node, 0, NULL, &Panel->RegistersSize);
    Status = Panel->Registers ? QcomPanelStart(Panel) : STATUS_DEVICE_CONFIGURATION_ERROR;
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomdpu: no brightness control: 0x%08lx\n", Status);
        QcomPanelClose(Panel);
        return NULL;
    }
    return Panel;
}

VOID
QcomPanelClose(
    _In_ PQCOM_PANEL Panel)
{
    ExAcquireFastMutex(&Panel->Lock);
    ASSERT(!Panel->Stopped);
    Panel->Stopped = TRUE;
    ExReleaseFastMutex(&Panel->Lock);
    QcomPanelRelease(Panel);
    QcomPanelDereference(Panel);
}
