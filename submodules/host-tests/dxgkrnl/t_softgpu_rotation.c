/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The software GPU engine and the Snapdragon display driver show a desktop and its pointer turned by quarter turns
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "sdk/lib/drivers/softgpu/vidpn.c"
#include "sdk/lib/drivers/softgpu/pointer.c"
#include "drivers/directx/qcomdpu/qcomdpu.c"
#include <hostrt.h>

/* The longer side needs more than one block of rows and does not end on a block */
#define WIDTH           37
#define HEIGHT          75
#define PANEL_PITCH     (WIDTH * 4 + 12)
#define SOURCE_PADDING  20
#define PRIMARY_OFFSET  4096
#define SLAB_PHYSICAL   0x10000000
#define BOOT_PHYSICAL   0x20000000
#define FRAMES_PHYSICAL 0x30000000
#define GUARD           0xDEADBEEF

static SOFTGPU_DEVICE Device;
static QCOM_DPU Dpu;
static ULONG Slab[65536], Boot[PANEL_PITCH / 4 * HEIGHT], Frames[32768], Registers[0x80000 / 4], Desktop[16384];
static ULONG PointerImages[2 * QCOM_DPU_POINTER_SIZE / 4], Stage[HEIGHT * QCOM_DPU_STAGE_ROWS];
static LONGLONG ReportedAddress;

static const D3DKMDT_VIDPN_PRESENT_PATH_ROTATION Rotations[] =
    { D3DKMDT_VPPR_IDENTITY, D3DKMDT_VPPR_ROTATE90, D3DKMDT_VPPR_ROTATE180, D3DKMDT_VPPR_ROTATE270 };

VOID
SoftGpuNotifyVsync(PSOFTGPU_DEVICE Display, PHYSICAL_ADDRESS Address)
{
    ReportedAddress = Address.QuadPart;
}

NTSTATUS NTAPI
KeDelayExecutionThread(KPROCESSOR_MODE Mode, BOOLEAN Alertable, PLARGE_INTEGER Interval)
{
    Registers[(DPU_PIPE_VIG0 + DPU_PIPE_SHOWN_ADDRESS) / 4] = Dpu.Address;
    return STATUS_SUCCESS;
}

static ULONG
SourceWidth(ULONG Turns)
{
    return Turns % 2 ? HEIGHT : WIDTH;
}

static ULONG
SourceHeight(ULONG Turns)
{
    return Turns % 2 ? WIDTH : HEIGHT;
}

/* The panel pixel that a desktop pixel lands on, one counterclockwise quarter turn after the other */
static VOID
Turn(ULONG Turns, LONG *X, LONG *Y)
{
    LONG Width = SourceWidth(Turns), Height = SourceHeight(Turns), Old;

    while (Turns--)
    {
        Old = *X;
        *X = *Y;
        *Y = Width - 1 - Old;
        Old = Width;
        Width = Height;
        Height = Old;
    }
}

static ULONG
Pixel(LONG X, LONG Y, ULONG Seed)
{
    return 0xFF000000 | (Seed << 16) | (Y << 8) | X;
}

static VOID
Paint(PVOID Surface, ULONG Pitch, ULONG Turns, ULONG Seed, const RECT *Rect)
{
    LONG X, Y;

    for (Y = Rect->top; Y < Rect->bottom; Y++)
    {
        for (X = Rect->left; X < Rect->right; X++)
            *(PULONG)((PUCHAR)Surface + Y * Pitch + X * 4) = Pixel(X, Y, Seed);
    }
}

static VOID
CheckPicture(PCSTR Case, const VOID *Screen, ULONG Turns, ULONG Seed, const RECT *Changed, ULONG ChangedSeed)
{
    ULONG Wrong = 0;
    LONG X, Y, PanelX, PanelY;

    for (Y = 0; Y < (LONG)SourceHeight(Turns); Y++)
    {
        for (X = 0; X < (LONG)SourceWidth(Turns); X++)
        {
            BOOLEAN New = Changed != NULL && X >= Changed->left && X < Changed->right && Y >= Changed->top && Y < Changed->bottom;

            PanelX = X;
            PanelY = Y;
            Turn(Turns, &PanelX, &PanelY);
            HOST_CHECK(PanelX >= 0 && PanelX < WIDTH && PanelY >= 0 && PanelY < HEIGHT);
            Wrong += *(const ULONG *)((const UCHAR *)Screen + PanelY * PANEL_PITCH + PanelX * 4) != Pixel(X, Y, New ? ChangedSeed : Seed);
        }
    }
    HOST_CHECK_MSG(Wrong == 0, "%s, %u quarter turns: %u pixels are wrong", Case, Turns, Wrong);
}

static VOID
Start(BOOLEAN Direct)
{
    ULONG i;

    RtlZeroMemory(&Device, sizeof(Device));
    RtlZeroMemory(&Dpu, sizeof(Dpu));
    RtlZeroMemory(Registers, sizeof(Registers));
    for (i = 0; i < RTL_NUMBER_OF(Frames); i++)
        Frames[i] = GUARD;
    Device.Magic = SOFTGPU_DEVICE_MAGIC;
    Device.Width = WIDTH;
    Device.Height = HEIGHT;
    Device.Scanout = Boot;
    Device.ScanoutPhys.QuadPart = BOOT_PHYSICAL;
    Device.ScanoutPitch = PANEL_PITCH;
    Device.ScanoutSize = sizeof(Boot);
    Device.FrameBuffer = Slab;
    Device.FrameBufferPhys.QuadPart = SLAB_PHYSICAL;
    Device.FrameBufferSize = sizeof(Slab);
    SoftGpuScanoutInitializeDevice(&Device);
    ExReInitializeRundownProtection(&Device.ScanoutRundown);
    Device.ScanoutVisible = Device.TimingActive = TRUE;
    Device.PlatformContext = &Dpu;
    if (!Direct)
        return;
    KeInitializeSpinLock(&Dpu.Lock);
    Dpu.Registers = (PUCHAR)Registers;
    Dpu.Direct = Dpu.FrameShown = TRUE;
    Dpu.FrameLayer = 1;
    Dpu.Address = Dpu.BootAddress = BOOT_PHYSICAL;
    Dpu.BootPitch = PANEL_PITCH;
    Dpu.PointerImages = (PUCHAR)PointerImages;
    Dpu.TurnedFrames = (PUCHAR)Frames;
    Dpu.TurnedPhysical.QuadPart = FRAMES_PHYSICAL;
    Dpu.TurnedFrameSize = ROUND_TO_PAGES(PANEL_PITCH * HEIGHT);
    Dpu.TurnStage = Stage;
    Registers[(DPU_PIPE_VIG0 + DPU_PIPE_SHOWN_ADDRESS) / 4] = BOOT_PHYSICAL;
    Device.PlatformDirectScanout = Device.PlatformHardwarePointer = Device.PlatformRotatesScanout = TRUE;
    Device.PlatformTurnRows = QcomDpuTurnNewRows;
}

/* Panel is for a primary that already has the size and direction of the panel */
static NTSTATUS
FlipSurface(ULONG Turns, ULONG Offset, BOOLEAN Panel)
{
    DXGKARG_SETVIDPNSOURCEADDRESS Args;
    SOFTGPU_ALLOC Allocation;

    RtlZeroMemory(&Args, sizeof(Args));
    RtlZeroMemory(&Allocation, sizeof(Allocation));
    Allocation.Magic = SOFTGPU_ALLOC_MAGIC;
    Allocation.Width = Panel ? WIDTH : SourceWidth(Turns);
    Allocation.Height = Panel ? HEIGHT : SourceHeight(Turns);
    Allocation.Pitch = Panel ? PANEL_PITCH : Allocation.Width * 4 + SOURCE_PADDING;
    Allocation.Size = Allocation.Pitch * Allocation.Height;
    Args.PrimaryAddress.QuadPart = SLAB_PHYSICAL + Offset;
    Args.hAllocation = &Allocation;
    return SoftGpuDdiSetVidPnSourceAddress(&Device, &Args);
}

static NTSTATUS
Flip(ULONG Turns, ULONG Offset)
{
    return FlipSurface(Turns, Offset, FALSE);
}

static VOID
PaintTurned(PVOID Surface, ULONG Turns, ULONG Seed)
{
    LONG X, Y, PanelX, PanelY;

    for (Y = 0; Y < (LONG)SourceHeight(Turns); Y++)
    {
        for (X = 0; X < (LONG)SourceWidth(Turns); X++)
        {
            PanelX = X;
            PanelY = Y;
            Turn(Turns, &PanelX, &PanelY);
            *(PULONG)((PUCHAR)Surface + PanelY * PANEL_PITCH + PanelX * 4) = Pixel(X, Y, Seed);
        }
    }
}

static NTSTATUS
Present(ULONG Turns, RECT *Rect)
{
    DXGKARG_PRESENT_DISPLAYONLY Args;

    RtlZeroMemory(&Args, sizeof(Args));
    Args.BytesPerPixel = 4;
    Args.Pitch = SourceWidth(Turns) * 4 + SOURCE_PADDING;
    Args.pSource = Desktop;
    Args.NumDirtyRects = 1;
    Args.pDirtyRect = Rect;
    return SoftGpuDdiPresentDisplayOnly(&Device, &Args);
}

/* The rest of a surface is painted in the source's own padding, which must never show */
static VOID
CopiedPictures(VOID)
{
    ULONG Turns;

    for (Turns = 0; Turns < RTL_NUMBER_OF(Rotations); Turns++)
    {
        const ULONG Pitch = SourceWidth(Turns) * 4 + SOURCE_PADDING;
        RECT Whole = { 0, 0, SourceWidth(Turns), SourceHeight(Turns) }, Part = { 5, 3, 33, 36 };

        Start(FALSE);
        HOST_CHECK(SoftGpuSetScanoutRotation(&Device, Rotations[Turns]) == STATUS_SUCCESS);
        Paint((PUCHAR)Slab + PRIMARY_OFFSET, Pitch, Turns, 1, &Whole);
        HOST_CHECK(Flip(Turns, PRIMARY_OFFSET) == STATUS_SUCCESS);
        CheckPicture("a flip", Boot, Turns, 1, NULL, 0);
        Paint(Desktop, Pitch, Turns, 2, &Whole);
        HOST_CHECK(Present(Turns, &Part) == STATUS_SUCCESS);
        CheckPicture("a changed part", Boot, Turns, 1, &Part, 2);
        if (Turns % 2)
            HOST_CHECK_MSG(Flip(Turns - 1, PRIMARY_OFFSET) == STATUS_GRAPHICS_INVALID_ALLOCATION_USAGE, "an upright surface is refused");
        if (Device.PresentStage != NULL)
            ExFreePoolWithTag(Device.PresentStage, SOFTGPU_POOL_TAG);
    }
}

static VOID
Vsync(LONGLONG Expected, PCSTR Case, ULONG Turns)
{
    Registers[DPU_INTERRUPT_STATUS / 4] = DPU_INTERRUPT_READ_POINTER0;
    HOST_CHECK(QcomDpuInterrupt(NULL, &Device));
    HOST_CHECK_MSG(ReportedAddress == Expected, "%s, %u quarter turns: vsync reports 0x%llx, expected 0x%llx", Case, Turns,
                   (long long)ReportedAddress, (long long)Expected);
}

/* The display driver fetches rows into its stage only when it reads them back from a surface, which is slow */
static VOID
CheckUntouched(ULONG Turns)
{
    ULONG i, Written = 0;

    for (i = 0; i < RTL_NUMBER_OF(Stage); i++)
        Written += Stage[i] != 0x5A5A5A5A;
    HOST_CHECK_MSG(Written == 0, "%u quarter turns: %u pixels were read back from the primary", Turns, Written);
}

/* The display driver shows a turned copy, and reports the primary the copy was made from once it is on the panel */
static VOID
ShownPictures(VOID)
{
    const ULONG Second = 65536;
    ULONG Turns, FrameSize, First, Address;
    LONG Y;

    for (Turns = 1; Turns < RTL_NUMBER_OF(Rotations); Turns++)
    {
        const ULONG Pitch = SourceWidth(Turns) * 4 + SOURCE_PADDING;
        RECT Whole = { 0, 0, SourceWidth(Turns), SourceHeight(Turns) }, Part = { 5, 3, 33, 36 };

        Start(TRUE);
        FrameSize = Dpu.TurnedFrameSize;
        HOST_CHECK(SoftGpuSetScanoutRotation(&Device, Rotations[Turns]) == STATUS_SUCCESS);
        Paint((PUCHAR)Slab + PRIMARY_OFFSET, Pitch, Turns, 1, &Whole);
        Paint((PUCHAR)Slab + Second, Pitch, Turns, 3, &Whole);

        HOST_CHECK(Flip(Turns, PRIMARY_OFFSET) == STATUS_SUCCESS);
        First = Registers[(DPU_PIPE_VIG0 + DPU_PIPE_ADDRESS) / 4] - FRAMES_PHYSICAL;
        HOST_CHECK(First == 0 || First == FrameSize);
        HOST_CHECK(Registers[(DPU_PIPE_VIG0 + DPU_PIPE_STRIDE) / 4] == PANEL_PITCH);
        CheckPicture("the first flip", (PUCHAR)Frames + First, Turns, 1, NULL, 0);
        Vsync(BOOT_PHYSICAL, "before the first frame", Turns);
        Registers[(DPU_PIPE_VIG0 + DPU_PIPE_SHOWN_ADDRESS) / 4] = FRAMES_PHYSICAL + First;
        Vsync(SLAB_PHYSICAL + PRIMARY_OFFSET, "the first frame", Turns);

        HOST_CHECK(Flip(Turns, Second) == STATUS_SUCCESS);
        Address = Registers[(DPU_PIPE_VIG0 + DPU_PIPE_ADDRESS) / 4] - FRAMES_PHYSICAL;
        HOST_CHECK_MSG(Address == (First ^ FrameSize), "the frame on the panel is not drawn over");
        CheckPicture("the second flip", (PUCHAR)Frames + Address, Turns, 3, NULL, 0);
        CheckPicture("the first frame stays", (PUCHAR)Frames + First, Turns, 1, NULL, 0);
        Vsync(SLAB_PHYSICAL + PRIMARY_OFFSET, "before the second frame", Turns);
        Registers[(DPU_PIPE_VIG0 + DPU_PIPE_SHOWN_ADDRESS) / 4] = FRAMES_PHYSICAL + Address;
        Vsync(SLAB_PHYSICAL + Second, "the second frame", Turns);

        Paint(Desktop, Pitch, Turns, 2, &Whole);
        RtlFillMemory(Stage, sizeof(Stage), 0x5A);
        HOST_CHECK(Present(Turns, &Part) == STATUS_SUCCESS);
        CheckUntouched(Turns);
        CheckPicture("a changed part in the display driver", (PUCHAR)Frames + Address, Turns, 3, &Part, 2);
        Paint(Desktop, Pitch, Turns, 4, &Whole);
        HOST_CHECK(Present(Turns, &Whole) == STATUS_SUCCESS);
        CheckUntouched(Turns);
        CheckPicture("a new picture in the display driver", (PUCHAR)Frames + Address, Turns, 4, NULL, 0);
        CheckPicture("the first frame still stays", (PUCHAR)Frames + First, Turns, 1, NULL, 0);
        for (Y = 0; Y < (LONG)SourceHeight(Turns); Y++)
            HOST_CHECK(!memcmp((PUCHAR)Slab + Second + Y * Pitch, (PUCHAR)Desktop + Y * Pitch, SourceWidth(Turns) * 4));

        /* Rows of a primary that is not on the panel stay out of its frame */
        QcomDpuTurnNewRows(&Device, PRIMARY_OFFSET, Slab, Pitch, &Part);
        CheckPicture("rows of another primary", (PUCHAR)Frames + Address, Turns, 4, NULL, 0);
        HOST_CHECK(Frames[2 * FrameSize / 4] == GUARD);

        /* Upright again, the primary itself is on the panel */
        HOST_CHECK(SoftGpuSetScanoutRotation(&Device, D3DKMDT_VPPR_IDENTITY) == STATUS_SUCCESS);
        HOST_CHECK(Flip(0, PRIMARY_OFFSET) == STATUS_SUCCESS);
        HOST_CHECK(Registers[(DPU_PIPE_VIG0 + DPU_PIPE_ADDRESS) / 4] == SLAB_PHYSICAL + PRIMARY_OFFSET);
        if (Device.PresentStage != NULL)
            ExFreePoolWithTag(Device.PresentStage, SOFTGPU_POOL_TAG);
    }
}

/* A primary that the compositor has turned is shown as it is, and drawing by the desktop turns into it */
static VOID
TurnedPrimaries(BOOLEAN Direct)
{
    ULONG Turns, i;

    for (Turns = 1; Turns < RTL_NUMBER_OF(Rotations); Turns++)
    {
        const D3DDDI_ROTATION Rotation = D3DDDI_ROTATION_IDENTITY + Turns;
        const ULONG Pitch = SourceWidth(Turns) * 4 + SOURCE_PADDING;
        PUCHAR Primary = (PUCHAR)Slab + PRIMARY_OFFSET;
        RECT Whole = { 0, 0, SourceWidth(Turns), SourceHeight(Turns) }, Part = { 5, 3, 33, 36 };

        Start(Direct);
        HOST_CHECK(SoftGpuSetScanoutRotation(&Device, Rotations[Turns]) == STATUS_SUCCESS);
        PaintTurned(Primary, Turns, 1);
        HOST_CHECK(SoftGpuNextFlipTurned(&Device, 0, Rotation) == STATUS_SUCCESS);
        HOST_CHECK(FlipSurface(Turns, PRIMARY_OFFSET, TRUE) == STATUS_SUCCESS);
        HOST_CHECK(Device.CurrentPrimaryTurned && Device.CurrentPrimaryPitch == PANEL_PITCH);
        if (Direct)
        {
            HOST_CHECK(Registers[(DPU_PIPE_VIG0 + DPU_PIPE_ADDRESS) / 4] == SLAB_PHYSICAL + PRIMARY_OFFSET);
            Registers[(DPU_PIPE_VIG0 + DPU_PIPE_SHOWN_ADDRESS) / 4] = SLAB_PHYSICAL + PRIMARY_OFFSET;
            Vsync(SLAB_PHYSICAL + PRIMARY_OFFSET, "a turned primary", Turns);
        }
        else
        {
            CheckPicture("a turned primary", Boot, Turns, 1, NULL, 0);
        }
        Paint(Desktop, Pitch, Turns, 2, &Whole);
        HOST_CHECK(Present(Turns, &Part) == STATUS_SUCCESS);
        CheckPicture("a changed part of a turned primary", Direct ? (PVOID)Primary : (PVOID)Boot, Turns, 1, &Part, 2);
        for (i = 0; Direct && i < RTL_NUMBER_OF(Frames); i++)
        {
            if (Frames[i] != GUARD)
                break;
        }
        HOST_CHECK_MSG(!Direct || i == RTL_NUMBER_OF(Frames), "%u quarter turns: the driver copies a turned primary", Turns);

        /* The announcement holds for one flip, and only for the turn of the path */
        Paint((PUCHAR)Slab + 65536, Pitch, Turns, 3, &Whole);
        HOST_CHECK(Flip(Turns, 65536) == STATUS_SUCCESS);
        HOST_CHECK(!Device.CurrentPrimaryTurned);
        HOST_CHECK(SoftGpuNextFlipTurned(&Device, 0, D3DDDI_ROTATION_IDENTITY + Turns % 3 + 1) == STATUS_SUCCESS);
        HOST_CHECK(FlipSurface(Turns, PRIMARY_OFFSET, TRUE) == STATUS_GRAPHICS_INVALID_ALLOCATION_USAGE);
        HOST_CHECK(!Device.CurrentPrimaryTurned && Device.NextFlipTurns == 0);

        /* Any other turn drops a turned primary, even one that keeps the size */
        HOST_CHECK(SoftGpuNextFlipTurned(&Device, 0, Rotation) == STATUS_SUCCESS);
        HOST_CHECK(FlipSurface(Turns, PRIMARY_OFFSET, TRUE) == STATUS_SUCCESS);
        HOST_CHECK(SoftGpuSetScanoutRotation(&Device, Rotations[(Turns + 2) % 4]) == STATUS_SUCCESS);
        HOST_CHECK(!Device.CurrentPrimaryValid);
        if (Device.PresentStage != NULL)
            ExFreePoolWithTag(Device.PresentStage, SOFTGPU_POOL_TAG);
    }
}

static VOID
FlipsOfTheOldMode(VOID)
{
    Start(FALSE);
    HOST_CHECK(Flip(0, PRIMARY_OFFSET) == STATUS_SUCCESS);
    Device.ArmedFlip = SOFTGPU_FLIP(WIDTH * 4, PRIMARY_OFFSET);
    HOST_CHECK(SoftGpuSetScanoutRotation(&Device, D3DKMDT_VPPR_ROTATE180) == STATUS_SUCCESS);
    HOST_CHECK_MSG(Device.CurrentPrimaryValid && Device.ArmedFlip != 0, "turned over, the primary keeps its size");
    HOST_CHECK(SoftGpuSetScanoutRotation(&Device, D3DKMDT_VPPR_ROTATE90) == STATUS_SUCCESS);
    HOST_CHECK_MSG(!Device.CurrentPrimaryValid && Device.ArmedFlip == 0, "on its side, the old primary is dropped");
}

/* Every visible pixel of the pointer lies on the panel pixel of the desktop pixel it covers */
static VOID
Pointers(BOOLEAN Hardware)
{
    static const POINT Places[] = { { 20, 20 }, { 1, 2 }, { 36, 36 }, { 0, 0 }, { 30, 74 }, { 74, 30 } };
    const LONG Width = 9, Height = 14, HotX = 2, HotY = 3;
    ULONG Turns, i, Wrong;
    LONG X, Y, PanelX, PanelY;

    for (Turns = 0; Turns < RTL_NUMBER_OF(Rotations); Turns++)
    {
        for (i = 0; i < RTL_NUMBER_OF(Places); i++)
        {
            if (Places[i].x >= (LONG)SourceWidth(Turns) || Places[i].y >= (LONG)SourceHeight(Turns))
                continue;
            Start(Hardware);
            HOST_CHECK(SoftGpuSetScanoutRotation(&Device, Rotations[Turns]) == STATUS_SUCCESS);
            RtlZeroMemory(Boot, sizeof(Boot));
            for (Y = 0; Y < Height; Y++)
            {
                for (X = 0; X < Width; X++)
                    Device.PointerPixels[Y * SOFTGPU_POINTER_MAX_WIDTH + X] = Pixel(X, Y, 7);
            }
            Device.PointerWidth = Width;
            Device.PointerHeight = Height;
            Device.PointerHotX = HotX;
            Device.PointerHotY = HotY;
            Device.PointerX = Places[i].x;
            Device.PointerY = Places[i].y;
            Device.PointerShapeGeneration = 1;
            Device.PointerShapeValid = Device.PointerVisible = TRUE;
            if (Hardware)
            {
                const ULONG *Pipe = &Registers[DPU_PIPE_DMA0 / 4];
                const ULONG *Image;
                ULONG Size, From, To;

                HOST_CHECK(SoftGpuPlatformUpdatePointer(&Device) == STATUS_SUCCESS);
                Image = PointerImages + Pipe[DPU_PIPE_ADDRESS / 4] / 4;
                Size = Pipe[DPU_PIPE_SOURCE_SIZE / 4];
                From = Pipe[DPU_PIPE_SOURCE_POSITION / 4];
                To = Pipe[DPU_PIPE_OUTPUT_POSITION / 4];
                HOST_CHECK(Size == Pipe[DPU_PIPE_OUTPUT_SIZE / 4] && Size != 0);
                HOST_CHECK((To & 0xFFFF) + (Size & 0xFFFF) <= WIDTH && (To >> 16) + (Size >> 16) <= HEIGHT);
                for (Y = 0; Y < (LONG)(Size >> 16); Y++)
                {
                    for (X = 0; X < (LONG)(Size & 0xFFFF); X++)
                        Boot[((To >> 16) + Y) * (PANEL_PITCH / 4) + (To & 0xFFFF) + X] =
                            Image[((From >> 16) + Y) * SOFTGPU_POINTER_MAX_WIDTH + (From & 0xFFFF) + X];
                }
            }
            else
            {
                SoftGpuPointerDrawLocked(&Device);
            }

            Wrong = 0;
            for (Y = 0; Y < (LONG)SourceHeight(Turns); Y++)
            {
                for (X = 0; X < (LONG)SourceWidth(Turns); X++)
                {
                    const LONG ShapeX = X - Places[i].x + HotX, ShapeY = Y - Places[i].y + HotY;
                    const BOOLEAN Covered = ShapeX >= 0 && ShapeX < Width && ShapeY >= 0 && ShapeY < Height;

                    PanelX = X;
                    PanelY = Y;
                    Turn(Turns, &PanelX, &PanelY);
                    Wrong += Boot[PanelY * (PANEL_PITCH / 4) + PanelX] != (Covered ? Pixel(ShapeX, ShapeY, 7) : 0);
                }
            }
            HOST_CHECK_MSG(Wrong == 0, "%s pointer at %d,%d, %u quarter turns: %u pixels are wrong", Hardware ? "hardware" : "drawn",
                           Places[i].x, Places[i].y, Turns, Wrong);
        }
    }
}

int
main(void)
{
    CopiedPictures();
    ShownPictures();
    TurnedPrimaries(FALSE);
    TurnedPrimaries(TRUE);
    FlipsOfTheOldMode();
    Pointers(FALSE);
    Pointers(TRUE);
    return HOST_CHECK_DONE();
}
