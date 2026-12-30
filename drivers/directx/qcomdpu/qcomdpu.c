/*
 * PROJECT:     LiberNT Qualcomm display driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Snapdragon 670 display processor platform provider for the software GPU engine
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "softgpu.h"
#include "softgpu_2d_core.h"
#include "vidpn_policy_core.h"
#include <libernt/drivers/fdtdrv.h>
#include "qcomdpu.h"
#include "panel.h"

#define QCOM_DPU_TAG            'uDcQ'
#define QCOM_DPU_COMPATIBLE     "qcom,sdm670-dpu"
#define QCOM_DPU_HIGHEST        0xFFFFFFFFLL
#define QCOM_DPU_FRAME_WAITS    50
/* Longer than two frames */
#define QCOM_DPU_LAST_FRAME_MS  40
#define QCOM_DPU_POINTER_STRIDE (SOFTGPU_POINTER_MAX_WIDTH * sizeof(ULONG))
#define QCOM_DPU_POINTER_SIZE   (QCOM_DPU_POINTER_STRIDE * SOFTGPU_POINTER_MAX_HEIGHT)
#define QCOM_DPU_TURNED_FRAMES  2
#define QCOM_DPU_STAGE_ROWS     32

typedef struct _QCOM_DPU
{
    PUCHAR Registers;
    ULONG RegistersSize;
    CM_PARTIAL_RESOURCE_DESCRIPTOR InterruptResource;
    PKINTERRUPT Interrupt;
    PQCOM_PANEL Panel;

    KSPIN_LOCK Lock;
    ULONG Address;
    ULONG FrameLayer;
    BOOLEAN Direct;
    BOOLEAN FrameShown;
    BOOLEAN PointerShown;
    BOOLEAN Dark;
    BOOLEAN PanelAsleep;
    ULONG Refresh;

    PUCHAR PointerImages;
    PHYSICAL_ADDRESS PointerPhysical;
    ULONG PointerImage;
    ULONG PointerGeneration;
    ULONG PointerTurns;

    /* The pipe cannot turn a picture: a turned desktop is shown from copies of its primaries. */
    PUCHAR TurnedFrames;
    PHYSICAL_ADDRESS TurnedPhysical;
    SIZE_T TurnedFrameSize;
    PULONG TurnStage;
    ULONG TurnedPrimary[QCOM_DPU_TURNED_FRAMES];

    ULONG BootAddress;
    ULONG BootPitch;
    KBUGCHECK_CALLBACK_RECORD BugCheckRecord;
} QCOM_DPU, *PQCOM_DPU;

static KBUGCHECK_CALLBACK_ROUTINE QcomDpuBugCheck;
static KSERVICE_ROUTINE QcomDpuInterrupt;

static
ULONG
QcomDpuRead(
    _In_ PQCOM_DPU Dpu,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Dpu->Registers + Offset));
}

static
VOID
QcomDpuWrite(
    _In_ PQCOM_DPU Dpu,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Dpu->Registers + Offset), Value);
}

static
VOID
QcomDpuCommit(
    _In_ PQCOM_DPU Dpu,
    _In_ ULONG Pipe)
{
    ULONG Layers = DPU_LAYERS_BORDER;

    if (Dpu->FrameShown && !Dpu->Dark)
    {
        Layers |= Dpu->FrameLayer;
        if (Dpu->PointerShown)
            Layers |= (Dpu->FrameLayer + 1) << DPU_LAYERS_DMA0_SHIFT;
    }
    QcomDpuWrite(Dpu, DPU_CONTROL + DPU_CONTROL_LAYERS, Layers);
    KeMemoryBarrier();
    QcomDpuWrite(Dpu, DPU_CONTROL + DPU_CONTROL_FLUSH,
                 QcomDpuRead(Dpu, DPU_CONTROL + DPU_CONTROL_FLUSH) | Pipe | DPU_FLUSH_MIXER0 | DPU_FLUSH_CONTROL);
}

static
VOID
QcomDpuShow(
    _Inout_ PQCOM_DPU Dpu,
    _In_ ULONG Address,
    _In_ ULONG Pitch,
    _In_ BOOLEAN Visible)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Dpu->Lock, &OldIrql);
    QcomDpuWrite(Dpu, DPU_PIPE_VIG0 + DPU_PIPE_ADDRESS, Address);
    QcomDpuWrite(Dpu, DPU_PIPE_VIG0 + DPU_PIPE_STRIDE, Pitch);
    Dpu->Address = Address;
    Dpu->FrameShown = Visible;
    QcomDpuCommit(Dpu, DPU_FLUSH_VIG0);
    KeReleaseSpinLock(&Dpu->Lock, OldIrql);
}

/* A pipe that is not read keeps the address of its last frame. */
static
ULONG
QcomDpuShownAddress(
    _In_ PQCOM_DPU Dpu)
{
    return Dpu->FrameShown && !Dpu->Dark ? QcomDpuRead(Dpu, DPU_PIPE_VIG0 + DPU_PIPE_SHOWN_ADDRESS) : Dpu->Address;
}

/* The frame a turned copy lies in, or QCOM_DPU_TURNED_FRAMES */
static
ULONG
QcomDpuTurnedFrame(
    _In_ PQCOM_DPU Dpu,
    _In_ ULONG Address)
{
    ULONG Frame;

    for (Frame = 0; Dpu->TurnedFrames && Frame < QCOM_DPU_TURNED_FRAMES; ++Frame)
    {
        if (Address == Dpu->TurnedPhysical.LowPart + Frame * Dpu->TurnedFrameSize)
            return Frame;
    }
    return QCOM_DPU_TURNED_FRAMES;
}

static
NTSTATUS
QcomDpuTurnRows(
    _In_ PSOFTGPU_DEVICE Device,
    _In_ const ULONG *Pixels,
    _In_ ULONG Pitch,
    _In_ ULONG QuarterTurns,
    _In_ const RECT *Rect,
    _In_ ULONG Frame)
{
    PQCOM_DPU Dpu = Device->PlatformContext;
    const ULONG Width = QuarterTurns % 2 ? Device->Height : Device->Width;
    const ULONG Height = QuarterTurns % 2 ? Device->Width : Device->Height;
    const RECT Staged = { 0, 0, Rect->right - Rect->left, Rect->bottom - Rect->top };
    RECT Turned;

    ASSERT(Frame < QCOM_DPU_TURNED_FRAMES);
    if (!SoftGpu2dRotateRect(Width, Height, QuarterTurns, Rect, &Turned))
        return STATUS_INVALID_PARAMETER;
    SoftGpu2dRotatePixels(Pixels, Pitch, &Staged, QuarterTurns, 0,
                          Dpu->TurnedFrames + Frame * Dpu->TurnedFrameSize + (SIZE_T)Turned.top * Dpu->BootPitch +
                              Turned.left * sizeof(ULONG),
                          Dpu->BootPitch, Turned.right - Turned.left, Turned.bottom - Turned.top);
    return STATUS_SUCCESS;
}

/* Surfaces are not in the CPU's cache, so their rows are fetched in one go before their pixels are spread. */
static
NTSTATUS
QcomDpuCopyTurned(
    _In_ PSOFTGPU_DEVICE Device,
    _In_ ULONG Primary,
    _In_ ULONG Pitch,
    _In_ ULONG QuarterTurns,
    _In_ const RECT *Rect,
    _In_ ULONG Frame)
{
    PQCOM_DPU Dpu = Device->PlatformContext;
    const ULONG Width = QuarterTurns % 2 ? Device->Height : Device->Width;
    const ULONG Height = QuarterTurns % 2 ? Device->Width : Device->Height;
    const ULONGLONG Offset = Primary - Device->FrameBufferPhys.QuadPart;
    const ULONG RowBytes = (Rect->right - Rect->left) * sizeof(ULONG);
    RECT Rows;
    LONG Row;
    NTSTATUS Status;

    ASSERT(Rect->left >= 0 && Rect->left < Rect->right && Rect->right <= (LONG)Width);
    ASSERT(Rect->top >= 0 && Rect->top < Rect->bottom && Rect->bottom <= (LONG)Height);
    if (Pitch < Width * sizeof(ULONG) || Offset > Device->FrameBufferSize ||
        (ULONGLONG)Pitch * (Height - 1) + Width * sizeof(ULONG) > Device->FrameBufferSize - Offset)
        return STATUS_INVALID_BUFFER_SIZE;

    Rows = *Rect;
    for (Rows.top = Rect->top; Rows.top < Rect->bottom; Rows.top = Rows.bottom)
    {
        Rows.bottom = min(Rows.top + QCOM_DPU_STAGE_ROWS, Rect->bottom);
        for (Row = Rows.top; Row < Rows.bottom; ++Row)
        {
            RtlCopyMemory((PUCHAR)Dpu->TurnStage + (SIZE_T)(Row - Rows.top) * RowBytes,
                          (PUCHAR)Device->FrameBuffer + Offset + (SIZE_T)Row * Pitch + Rows.left * sizeof(ULONG),
                          RowBytes);
        }
        Status = QcomDpuTurnRows(Device, Dpu->TurnStage, RowBytes, QuarterTurns, &Rows, Frame);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    KeMemoryBarrier();
    return STATUS_SUCCESS;
}

static
NTSTATUS
QcomDpuShowTurned(
    _In_ PSOFTGPU_DEVICE Device,
    _In_ ULONG Primary,
    _In_ ULONG Pitch,
    _In_ ULONG QuarterTurns,
    _In_ BOOLEAN Visible)
{
    PQCOM_DPU Dpu = Device->PlatformContext;
    LARGE_INTEGER Delay;
    RECT Picture;
    ULONG Frame, Waits;
    NTSTATUS Status;

    /* The frame that is not on the panel is free once the last one is. */
    Delay.QuadPart = -10000;
    for (Waits = 0; Waits < QCOM_DPU_FRAME_WAITS && QcomDpuShownAddress(Dpu) != Dpu->Address; ++Waits)
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    Frame = QcomDpuTurnedFrame(Dpu, Dpu->Address) == 0 ? 1 : 0;

    Picture.left = 0;
    Picture.top = 0;
    Picture.right = QuarterTurns % 2 ? Device->Height : Device->Width;
    Picture.bottom = QuarterTurns % 2 ? Device->Width : Device->Height;
    if (Visible)
    {
        Status = QcomDpuCopyTurned(Device, Primary, Pitch, QuarterTurns, &Picture, Frame);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    Dpu->TurnedPrimary[Frame] = Primary;
    KeMemoryBarrier();
    QcomDpuShow(Dpu, Dpu->TurnedPhysical.LowPart + (ULONG)(Frame * Dpu->TurnedFrameSize), Dpu->BootPitch, Visible);
    return STATUS_SUCCESS;
}

/* A frame that shows another primary by now gets the rows with that primary. */
static
VOID
QcomDpuTurnNewRows(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ ULONGLONG PrimaryOffset,
    _In_ const ULONG *Pixels,
    _In_ ULONG Pitch,
    _In_ const RECT *Rect)
{
    PQCOM_DPU Dpu = Device->PlatformContext;
    const ULONG QuarterTurns = SoftGpuVidPnQuarterTurns(Device->ScanoutRotation);
    const ULONG Frame = QcomDpuTurnedFrame(Dpu, Dpu->Address);

    if (QuarterTurns && Frame < QCOM_DPU_TURNED_FRAMES &&
        Dpu->TurnedPrimary[Frame] == (ULONG)(Device->FrameBufferPhys.QuadPart + PrimaryOffset))
    {
        (VOID)QcomDpuTurnRows(Device, Pixels, Pitch, QuarterTurns, Rect, Frame);
    }
}

/* Comes when the panel starts to take a frame, also at times when dxgkrnl doesn't pass interrupts on. */
static
BOOLEAN
NTAPI
QcomDpuInterrupt(
    _In_ PKINTERRUPT Interrupt,
    _In_ PVOID ServiceContext)
{
    PSOFTGPU_DEVICE Device = ServiceContext;
    PQCOM_DPU Dpu = Device->PlatformContext;
    PHYSICAL_ADDRESS Address;
    ULONG Frame;

    UNREFERENCED_PARAMETER(Interrupt);
    if (!(QcomDpuRead(Dpu, DPU_INTERRUPT_STATUS) & DPU_INTERRUPT_READ_POINTER0))
        return FALSE;
    QcomDpuWrite(Dpu, DPU_INTERRUPT_CLEAR, DPU_INTERRUPT_READ_POINTER0);
    Address.QuadPart = QcomDpuShownAddress(Dpu);
    Frame = QcomDpuTurnedFrame(Dpu, Address.LowPart);
    if (Frame < QCOM_DPU_TURNED_FRAMES)
        Address.QuadPart = Dpu->TurnedPrimary[Frame];
    SoftGpuNotifyVsync(Device, Address);
    return TRUE;
}

static
VOID
QcomDpuControlVsync(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ BOOLEAN Enable)
{
    PQCOM_DPU Dpu = Device->PlatformContext;

    QcomDpuWrite(Dpu, DPU_INTERRUPT_CLEAR, DPU_INTERRUPT_READ_POINTER0);
    QcomDpuWrite(Dpu, DPU_INTERRUPT_ENABLE, Enable ? DPU_INTERRUPT_READ_POINTER0 : 0);
}

static
VOID
NTAPI
QcomDpuBugCheck(
    _In_ PVOID Buffer,
    _In_ ULONG Length)
{
    PQCOM_DPU Dpu = Buffer;

    UNREFERENCED_PARAMETER(Length);
    QcomDpuWrite(Dpu, DPU_INTERRUPT_ENABLE, 0);
    QcomDpuWrite(Dpu, DPU_PIPE_VIG0 + DPU_PIPE_ADDRESS, Dpu->BootAddress);
    QcomDpuWrite(Dpu, DPU_PIPE_VIG0 + DPU_PIPE_STRIDE, Dpu->BootPitch);
    Dpu->FrameShown = TRUE;
    Dpu->PointerShown = FALSE;
    Dpu->Dark = FALSE;
    QcomDpuCommit(Dpu, DPU_FLUSH_VIG0);
}

static
NTSTATUS
QcomDpuOpen(
    _In_ PDXGK_INTERFACE DxgkInterface,
    _Out_ PQCOM_DPU *Opened)
{
    PCM_PARTIAL_RESOURCE_LIST Resources;
    DXGK_DEVICE_INFO Information;
    FDT_DRIVER_TREE Tree;
    PQCOM_DPU Dpu;
    ULONG Index;
    NTSTATUS Status;

    *Opened = NULL;
    Status = DxgkInterface->DxgkCbGetDeviceInformation(DxgkInterface->DeviceHandle, &Information);
    if (!NT_SUCCESS(Status))
        return Status;
    Dpu = ExAllocatePoolZero(NonPagedPool, sizeof(*Dpu), QCOM_DPU_TAG);
    if (!Dpu)
        return STATUS_INSUFFICIENT_RESOURCES;
    KeInitializeSpinLock(&Dpu->Lock);
    KeInitializeCallbackRecord(&Dpu->BugCheckRecord);

    Status = FdtDriverOpen(Information.PhysicalDeviceObject, &Tree);
    if (NT_SUCCESS(Status))
    {
        Index = FdtDriverFindChild(&Tree, Tree.Node, QCOM_DPU_COMPATIBLE);
        if (Index != FDT_NO_NODE)
            Dpu->Registers = FdtDriverMapReg(&Tree, Index, 0, NULL, &Dpu->RegistersSize);
        if (Dpu->Registers)
            Dpu->Panel = QcomPanelOpen(&Tree);
        FdtDriverClose(&Tree);
        if (!Dpu->Registers)
            Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Dpu, QCOM_DPU_TAG);
        return Status;
    }

    if (Information.TranslatedResourceList && Information.TranslatedResourceList->Count)
    {
        Resources = &Information.TranslatedResourceList->List[0].PartialResourceList;
        for (Index = 0; Index < Resources->Count; ++Index)
        {
            if (Resources->PartialDescriptors[Index].Type == CmResourceTypeInterrupt)
                Dpu->InterruptResource = Resources->PartialDescriptors[Index];
        }
    }
    *Opened = Dpu;
    return STATUS_SUCCESS;
}

/* The boot loader leaves the panel refreshing by itself from the first pipe. Anything else keeps the copies. */
static
BOOLEAN
QcomDpuShowsBootFrame(
    _In_ PSOFTGPU_DEVICE Device,
    _In_ PQCOM_DPU Dpu)
{
    ULONG Layers = QcomDpuRead(Dpu, DPU_CONTROL + DPU_CONTROL_LAYERS);

    Dpu->FrameLayer = Layers & DPU_LAYERS_VIG0_MASK;
    return Layers == (DPU_LAYERS_BORDER | Dpu->FrameLayer) &&
           Dpu->FrameLayer > 0 && Dpu->FrameLayer < DPU_LAYERS_VIG0_MASK &&
           QcomDpuRead(Dpu, DPU_PIPE_VIG0 + DPU_PIPE_ADDRESS) == Device->ScanoutPhys.QuadPart &&
           QcomDpuRead(Dpu, DPU_PIPE_VIG0 + DPU_PIPE_STRIDE) == Device->ScanoutPitch &&
           QcomDpuRead(Dpu, DPU_PIPE_VIG0 + DPU_PIPE_FORMAT) == DPU_PIPE_FORMAT_BGRA8888 &&
           QcomDpuRead(Dpu, DPU_PIPE_VIG0 + DPU_PIPE_UNPACK) == DPU_PIPE_UNPACK_BGRA &&
           QcomDpuRead(Dpu, DPU_PIPE_VIG0 + DPU_PIPE_SOURCE_SIZE) == DPU_SIZE(Device->Width, Device->Height) &&
           (QcomDpuRead(Dpu, DPU_PINGPONG0 + DPU_PINGPONG_REFRESH) & DPU_PINGPONG_REFRESH_ENABLE);
}

NTSTATUS
SoftGpuPlatformValidatePdo(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    return PhysicalDeviceObject != NULL ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS
SoftGpuPlatformQueryStart(
    _In_ PSOFTGPU_DEVICE Device,
    _In_ PDXGK_INTERFACE DxgkInterface,
    _Out_ PSOFTGPU_PLATFORM_CONFIG Config)
{
    DXGK_DISPLAY_INFORMATION PostDisplay;
    ULONGLONG VisibleLength;
    PQCOM_DPU Dpu;
    NTSTATUS Status;

    RtlZeroMemory(Config, sizeof(*Config));
    Status = SoftGpuAcquirePostDisplay(DxgkInterface, &PostDisplay, &VisibleLength);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!PostDisplay.Width)
        return STATUS_GRAPHICS_NOT_POST_DEVICE_DRIVER;
    Config->Width = PostDisplay.Width;
    Config->Height = PostDisplay.Height;
    Config->Format = PostDisplay.ColorFormat;
    Config->ScanoutPhysicalAddress = PostDisplay.PhysicAddress;
    Config->ScanoutPitch = PostDisplay.Pitch;
    Config->ScanoutSize = VisibleLength;
    Config->SystemDisplayDirect = TRUE;
    Config->HighestFrameBufferAddress.QuadPart = QCOM_DPU_HIGHEST;
    Config->SharesSystemMemory = TRUE;
    Status = SoftGpu2dComputeAllocationSlabSize(Config->Width, Config->Height,
                                                SoftGpuWorkingSurfaceCount(Config->Width, Config->Height),
                                                MAXULONG_PTR, &Config->PreferredAllocationSlabSize);
    if (!NT_SUCCESS(Status) || Device->PlatformContext)
        return Status;

    Status = QcomDpuOpen(DxgkInterface, &Dpu);
    if (!NT_SUCCESS(Status))
        return Status;
    Dpu->BootAddress = PostDisplay.PhysicAddress.LowPart;
    Dpu->BootPitch = PostDisplay.Pitch;
    Device->PlatformContext = Dpu;
    return STATUS_SUCCESS;
}

ULONG
SoftGpuPlatformDmaBufferPrivateDataSize(VOID)
{
    return 0;
}

ULONG
SoftGpuPlatformDmaBufferSegmentSet(VOID)
{
    return 0;
}

static
VOID
QcomDpuFreeImages(
    _Inout_ PQCOM_DPU Dpu)
{
    MmFreeContiguousMemorySpecifyCache(Dpu->PointerImages, 2 * QCOM_DPU_POINTER_SIZE, MmWriteCombined);
    Dpu->PointerImages = NULL;
    if (Dpu->TurnedFrames)
        MmFreeContiguousMemorySpecifyCache(Dpu->TurnedFrames, QCOM_DPU_TURNED_FRAMES * Dpu->TurnedFrameSize,
                                           MmWriteCombined);
    Dpu->TurnedFrames = NULL;
    if (Dpu->TurnStage)
        ExFreePoolWithTag(Dpu->TurnStage, QCOM_DPU_TAG);
    Dpu->TurnStage = NULL;
}

NTSTATUS
SoftGpuPlatformStartScanout(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PQCOM_DPU Dpu = Device->PlatformContext;
    PHYSICAL_ADDRESS Low, High, Boundary;
    ULONG Blend;
    NTSTATUS Status;

    if (Dpu->Panel)
        Device->ChildOutputTechnology = D3DKMDT_VOT_INTERNAL;
    if (!QcomDpuShowsBootFrame(Device, Dpu) || Dpu->InterruptResource.Type != CmResourceTypeInterrupt)
    {
        DPRINT1("qcomdpu: unexpected boot loader setup (layers %lx, address %lx, refresh %lx), frames are copied\n",
                QcomDpuRead(Dpu, DPU_CONTROL + DPU_CONTROL_LAYERS), QcomDpuRead(Dpu, DPU_PIPE_VIG0 + DPU_PIPE_ADDRESS),
                QcomDpuRead(Dpu, DPU_PINGPONG0 + DPU_PINGPONG_REFRESH));
        return STATUS_NOT_SUPPORTED;
    }

    Low.QuadPart = 0;
    High.QuadPart = QCOM_DPU_HIGHEST;
    Boundary.QuadPart = 0;
    Dpu->PointerImages = MmAllocateContiguousMemorySpecifyCache(2 * QCOM_DPU_POINTER_SIZE, Low, High, Boundary,
                                                                MmWriteCombined);
    if (!Dpu->PointerImages)
        return STATUS_INSUFFICIENT_RESOURCES;
    Dpu->PointerPhysical = MmGetPhysicalAddress(Dpu->PointerImages);

    /* Without room for turned frames the desktop only stands upright. */
    Dpu->TurnedFrameSize = ROUND_TO_PAGES((SIZE_T)Dpu->BootPitch * Device->Height);
    Dpu->TurnStage = ExAllocatePoolWithTag(NonPagedPool,
                                           max(Device->Width, Device->Height) * QCOM_DPU_STAGE_ROWS * sizeof(ULONG),
                                           QCOM_DPU_TAG);
    if (Dpu->TurnStage)
        Dpu->TurnedFrames = MmAllocateContiguousMemorySpecifyCache(QCOM_DPU_TURNED_FRAMES * Dpu->TurnedFrameSize,
                                                                   Low, High, Boundary, MmWriteCombined);
    if (Dpu->TurnedFrames)
        Dpu->TurnedPhysical = MmGetPhysicalAddress(Dpu->TurnedFrames);
    else
        DPRINT1("qcomdpu: no memory for turned frames\n");

    QcomDpuControlVsync(Device, FALSE);
    Status = IoConnectInterrupt(&Dpu->Interrupt, QcomDpuInterrupt, Device, NULL,
                                Dpu->InterruptResource.u.Interrupt.Vector,
                                (KIRQL)Dpu->InterruptResource.u.Interrupt.Level,
                                (KIRQL)Dpu->InterruptResource.u.Interrupt.Level, LevelSensitive,
                                Dpu->InterruptResource.ShareDisposition == CmResourceShareShared,
                                Dpu->InterruptResource.u.Interrupt.Affinity, FALSE);
    if (!NT_SUCCESS(Status))
    {
        QcomDpuFreeImages(Dpu);
        return Status;
    }

    Blend = DPU_MIXER0 + DPU_MIXER_BLEND(Dpu->FrameLayer - 1);
    QcomDpuWrite(Dpu, Blend, DPU_BLEND_PIXEL_ALPHA);
    QcomDpuWrite(Dpu, Blend + DPU_MIXER_BLEND_ALPHA, DPU_BLEND_ALPHA_OPAQUE);
    Dpu->Address = Dpu->BootAddress;
    Dpu->FrameShown = TRUE;
    Dpu->Direct = TRUE;
    Device->PlatformControlVsync = QcomDpuControlVsync;
    Device->PlatformDirectScanout = TRUE;
    Device->PlatformHardwarePointer = TRUE;
    Device->PlatformRotatesScanout = Dpu->TurnedFrames != NULL;
    Device->PlatformTurnRows = Dpu->TurnedFrames != NULL ? QcomDpuTurnNewRows : NULL;
    (VOID)KeRegisterBugCheckCallback(&Dpu->BugCheckRecord, QcomDpuBugCheck, Dpu, sizeof(*Dpu), (PUCHAR)"qcomdpu");
    DPRINT1("qcomdpu: %lux%lu, surfaces at %I64x, %Iu bytes\n", Device->Width, Device->Height,
            Device->FrameBufferPhys.QuadPart, Device->FrameBufferSize);
    return STATUS_SUCCESS;
}

NTSTATUS
SoftGpuPlatformStopScanout(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PQCOM_DPU Dpu = Device->PlatformContext;
    LARGE_INTEGER Delay;
    ULONG Waits;

    if (!Dpu)
        return STATUS_SUCCESS;
    if (Dpu->Direct)
    {
        if (Dpu->Dark)
            (VOID)SoftGpuPlatformSetDisplayPower(Device, TRUE);
        (VOID)KeDeregisterBugCheckCallback(&Dpu->BugCheckRecord);
        QcomDpuControlVsync(Device, FALSE);
        Device->PlatformControlVsync = NULL;
        IoDisconnectInterrupt(Dpu->Interrupt);

        /* The surfaces are freed after this. */
        Dpu->PointerShown = FALSE;
        Dpu->Dark = FALSE;
        QcomDpuShow(Dpu, Dpu->BootAddress, Dpu->BootPitch, TRUE);
        Delay.QuadPart = -10000;
        for (Waits = 0; Waits < QCOM_DPU_FRAME_WAITS && QcomDpuShownAddress(Dpu) != Dpu->BootAddress; ++Waits)
            KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        if (Waits == QCOM_DPU_FRAME_WAITS)
            DPRINT1("qcomdpu: the boot frame did not come back\n");
        Device->PlatformDirectScanout = FALSE;
        Device->PlatformHardwarePointer = FALSE;
        Device->PlatformRotatesScanout = FALSE;
        Device->PlatformTurnRows = NULL;
        QcomDpuFreeImages(Dpu);
    }
    Device->PlatformContext = NULL;
    if (Dpu->Panel)
        QcomPanelClose(Dpu->Panel);
    MmUnmapIoSpace(Dpu->Registers, Dpu->RegistersSize);
    ExFreePoolWithTag(Dpu, QCOM_DPU_TAG);
    return STATUS_SUCCESS;
}

NTSTATUS
SoftGpuPlatformSetPrimary(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ PHYSICAL_ADDRESS PrimaryAddress,
    _In_ ULONG Pitch,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ BOOLEAN Visible)
{
    PQCOM_DPU Dpu = Device->PlatformContext;
    const ULONG QuarterTurns = Device->ShownPrimaryTurned ? 0 : SoftGpuVidPnQuarterTurns(Device->ScanoutRotation);

    ASSERT(Dpu && Dpu->Direct);
    ASSERT(Width == (QuarterTurns % 2 ? Device->Height : Device->Width));
    ASSERT(Height == (QuarterTurns % 2 ? Device->Width : Device->Height));
    if (QuarterTurns)
        return QcomDpuShowTurned(Device, PrimaryAddress.LowPart, Pitch, QuarterTurns, Visible);
    QcomDpuShow(Dpu, PrimaryAddress.LowPart, Pitch, Visible);
    return STATUS_SUCCESS;
}

NTSTATUS
SoftGpuPlatformPresentDisplayOnly(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGKARG_PRESENT_DISPLAYONLY *PresentDisplayOnly)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(PresentDisplayOnly);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
SoftGpuPlatformUpdatePointer(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PQCOM_DPU Dpu = Device->PlatformContext;
    const ULONG QuarterTurns = SoftGpuVidPnQuarterTurns(Device->PointerRotation);
    LONGLONG Left, Top, Right, Bottom;
    ULONG X, Y, Width, Height;
    PUCHAR Image;
    RECT Shape;
    KIRQL OldIrql;
    BOOLEAN Shown;

    if (!Dpu || !Dpu->Direct)
        return STATUS_DEVICE_NOT_READY;
    SoftGpuPointerPlace(Device, &Left, &Top, &Width, &Height);
    Right = min(Left + Width, Device->Width);
    Bottom = min(Top + Height, Device->Height);
    X = (ULONG)max(Left, 0);
    Y = (ULONG)max(Top, 0);
    Shown = Device->PointerVisible && Device->PointerShapeValid && Right > X && Bottom > Y;
    if (Shown && (Dpu->PointerGeneration != Device->PointerShapeGeneration || Dpu->PointerTurns != QuarterTurns))
    {
        Dpu->PointerImage ^= 1;
        Image = Dpu->PointerImages + Dpu->PointerImage * QCOM_DPU_POINTER_SIZE;
        Shape.left = 0;
        Shape.top = 0;
        Shape.right = (LONG)Device->PointerWidth;
        Shape.bottom = (LONG)Device->PointerHeight;
        RtlZeroMemory(Image, QCOM_DPU_POINTER_SIZE);
        SoftGpu2dRotatePixels(Device->PointerPixels, QCOM_DPU_POINTER_STRIDE, &Shape, QuarterTurns, 0,
                              Image, QCOM_DPU_POINTER_STRIDE, (LONG)Width, (LONG)Height);
        Dpu->PointerGeneration = Device->PointerShapeGeneration;
        Dpu->PointerTurns = QuarterTurns;
    }

    KeAcquireSpinLock(&Dpu->Lock, &OldIrql);
    Dpu->PointerShown = Shown;
    if (Shown)
    {
        const ULONG Size = DPU_SIZE((ULONG)Right - X, (ULONG)Bottom - Y);

        QcomDpuWrite(Dpu, DPU_PIPE_DMA0 + DPU_PIPE_SOURCE_SIZE, Size);
        QcomDpuWrite(Dpu, DPU_PIPE_DMA0 + DPU_PIPE_IMAGE_SIZE,
                     DPU_SIZE(SOFTGPU_POINTER_MAX_WIDTH, SOFTGPU_POINTER_MAX_HEIGHT));
        QcomDpuWrite(Dpu, DPU_PIPE_DMA0 + DPU_PIPE_SOURCE_POSITION, DPU_SIZE((ULONG)(X - Left), (ULONG)(Y - Top)));
        QcomDpuWrite(Dpu, DPU_PIPE_DMA0 + DPU_PIPE_OUTPUT_SIZE, Size);
        QcomDpuWrite(Dpu, DPU_PIPE_DMA0 + DPU_PIPE_OUTPUT_POSITION, DPU_SIZE(X, Y));
        QcomDpuWrite(Dpu, DPU_PIPE_DMA0 + DPU_PIPE_ADDRESS,
                     Dpu->PointerPhysical.LowPart + Dpu->PointerImage * QCOM_DPU_POINTER_SIZE);
        QcomDpuWrite(Dpu, DPU_PIPE_DMA0 + DPU_PIPE_STRIDE, QCOM_DPU_POINTER_STRIDE);
        QcomDpuWrite(Dpu, DPU_PIPE_DMA0 + DPU_PIPE_FORMAT, DPU_PIPE_FORMAT_BGRA8888);
        QcomDpuWrite(Dpu, DPU_PIPE_DMA0 + DPU_PIPE_UNPACK, DPU_PIPE_UNPACK_BGRA);
        QcomDpuWrite(Dpu, DPU_PIPE_DMA0 + DPU_PIPE_OPERATION, 0);
        QcomDpuWrite(Dpu, DPU_PIPE_DMA0 + DPU_PIPE_FETCH, DPU_PIPE_FETCH_DEFAULT);
    }
    QcomDpuCommit(Dpu, DPU_FLUSH_DMA0);
    KeReleaseSpinLock(&Dpu->Lock, OldIrql);
    return STATUS_SUCCESS;
}

VOID
SoftGpuPlatformScanoutWritten(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const RECT *Rect)
{
    PQCOM_DPU Dpu = Device->PlatformContext;
    ULONG QuarterTurns = SoftGpuVidPnQuarterTurns(Device->ScanoutRotation);
    ULONG Frame, Primary, Pitch;
    KIRQL OldIrql;
    BOOLEAN Valid;

    if (!Dpu || !Dpu->Direct)
        return;
    KeAcquireSpinLock(&Device->ScanoutLock, &OldIrql);
    Valid = Device->CurrentPrimaryValid;
    Primary = (ULONG)(Device->FrameBufferPhys.QuadPart + Device->CurrentPrimaryOffset);
    Pitch = Device->CurrentPrimaryPitch;
    if (Device->CurrentPrimaryTurned)
        QuarterTurns = 0;
    KeReleaseSpinLock(&Device->ScanoutLock, OldIrql);
    Frame = QcomDpuTurnedFrame(Dpu, Dpu->Address);
    if (Valid && QuarterTurns && Frame < QCOM_DPU_TURNED_FRAMES && Dpu->TurnedPrimary[Frame] == Primary)
        (VOID)QcomDpuCopyTurned(Device, Primary, Pitch, QuarterTurns, Rect, Frame);
    if (!Valid && Dpu->Address != Dpu->BootAddress)
        QcomDpuShow(Dpu, Dpu->BootAddress, Dpu->BootPitch, TRUE);
}

VOID
SoftGpuPlatformFillNodeMetadata(
    _In_ ULONG NodeOrdinal,
    _Out_ DXGKARG_GETNODEMETADATA *GetNodeMetadata)
{
    static const WCHAR FriendlyName[] = L"3D";

    UNREFERENCED_PARAMETER(NodeOrdinal);
    GetNodeMetadata->EngineType = DXGK_ENGINE_TYPE_3D;
    RtlCopyMemory(GetNodeMetadata->FriendlyName, FriendlyName, sizeof(FriendlyName));
}

VOID
SoftGpuPlatformInitializeTiming(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    InterlockedExchange(&Device->ScanoutVBlankAvailable, 0);
}

BOOLEAN
SoftGpuPlatformWaitForVerticalBlank(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    UNREFERENCED_PARAMETER(Device);
    return FALSE;
}

NTSTATUS
SoftGpuPlatformQueryScanLine(
    _In_ PSOFTGPU_DEVICE Device,
    _Inout_ PDXGKARG_GETSCANLINE GetScanLine)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(GetScanLine);
    return STATUS_NOT_SUPPORTED;
}

/* The display processor reads memory without looking into the CPU's caches. */
MEMORY_CACHING_TYPE
SoftGpuPlatformSegmentCacheType(VOID)
{
    return MmWriteCombined;
}

static
VOID
QcomDpuSetDark(
    _Inout_ PQCOM_DPU Dpu,
    _In_ BOOLEAN Dark)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Dpu->Lock, &OldIrql);
    Dpu->Dark = Dark;
    QcomDpuCommit(Dpu, 0);
    KeReleaseSpinLock(&Dpu->Lock, OldIrql);
}

static
VOID
QcomDpuLastFrame(VOID)
{
    LARGE_INTEGER Delay;

    Delay.QuadPart = -10000LL * QCOM_DPU_LAST_FRAME_MS;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}

/* The panel sleeps and the processor sends no frames, so it does not read memory either.
 * TODO: the clocks and supplies of both stay on. */
NTSTATUS
SoftGpuPlatformSetDisplayPower(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ BOOLEAN On)
{
    PQCOM_DPU Dpu = Device->PlatformContext;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();
    if (!Dpu || !Dpu->Direct)
        return STATUS_NOT_SUPPORTED;

    if (!On)
    {
        if (Dpu->Panel)
            Status = QcomPanelBlank(Dpu->Panel);
        QcomDpuSetDark(Dpu, TRUE);
        if (!Dpu->Panel || !NT_SUCCESS(Status))
        {
            /* Black pixels emit no light */
            DPRINT1("qcomdpu: the panel stays on: 0x%08lx\n", Status);
            return STATUS_SUCCESS;
        }
        Dpu->Refresh = QcomDpuRead(Dpu, DPU_PINGPONG0 + DPU_PINGPONG_REFRESH);
        QcomDpuWrite(Dpu, DPU_PINGPONG0 + DPU_PINGPONG_REFRESH, Dpu->Refresh & ~DPU_PINGPONG_REFRESH_ENABLE);
        QcomDpuLastFrame();
        Dpu->PanelAsleep = TRUE;
        Status = QcomPanelSleep(Dpu->Panel);
        if (!NT_SUCCESS(Status))
            DPRINT1("qcomdpu: the panel does not go to sleep: 0x%08lx\n", Status);
        return STATUS_SUCCESS;
    }

    if (Dpu->PanelAsleep)
        Status = QcomPanelWake(Dpu->Panel);
    QcomDpuSetDark(Dpu, FALSE);
    if (Dpu->PanelAsleep)
    {
        QcomDpuWrite(Dpu, DPU_PINGPONG0 + DPU_PINGPONG_REFRESH, Dpu->Refresh);
        if (!NT_SUCCESS(Status))
            DPRINT1("qcomdpu: the panel does not wake: 0x%08lx\n", Status);
        Status = QcomPanelUnblank(Dpu->Panel);
        if (!NT_SUCCESS(Status))
            DPRINT1("qcomdpu: the panel does not show its picture: 0x%08lx\n", Status);
        Dpu->PanelAsleep = FALSE;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
SoftGpuPlatformQueryDescriptor(
    _In_ PSOFTGPU_DEVICE Device,
    _Inout_ PDXGK_DEVICE_DESCRIPTOR DeviceDescriptor)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(DeviceDescriptor);
    return STATUS_MONITOR_NO_DESCRIPTOR;
}

VOID
SoftGpuPlatformAdapterStarted(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    UNREFERENCED_PARAMETER(Device);
}

VOID
SoftGpuPlatformAdapterStopping(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    UNREFERENCED_PARAMETER(Device);
}

VOID
SoftGpuPlatformAdapterRemoved(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    UNREFERENCED_PARAMETER(Device);
}

NTSTATUS
SoftGpuPlatformQueryInterface(
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ PQUERY_INTERFACE QueryInterface)
{
    PQCOM_DPU Dpu = Device->PlatformContext;

    return Dpu && Dpu->Panel ? QcomPanelQueryInterface(Dpu->Panel, QueryInterface) : STATUS_NOT_SUPPORTED;
}
