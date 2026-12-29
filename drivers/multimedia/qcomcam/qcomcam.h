/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver state
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <ntifs.h>
#include <windef.h>
#include <ks.h>
#include <ksmedia.h>
#include <libernt/drivers/fdtdrv.h>
#include <libernt/drivers/qcomspmi.h>
#include "camera.h"
#include "convert.h"
#include "autofocus.h"
#define NDEBUG
#include <debug.h>

#define CAM_TAG                     'mCcQ'
/* Two belong to the writer, one waits, and one is converted */
#define CAM_BUFFER_COUNT            4
#define CAM_NO_BUFFER               MAXULONG
#define CAM_MODE_COUNT              4
#define CAM_FRAME_INTERVAL          333333
#define CAM_FRAME_RATE              30
/* A new exposure needs two frames to reach the memory */
#define CAM_CONTROL_FRAMES          4
#define CAM_STALL_MILLISECONDS      1000
/* Threads that help with the pictures of one camera */
#define CAM_HELPER_COUNT            3

typedef struct _CAM_DEVICE CAM_DEVICE, *PCAM_DEVICE;

typedef struct _CAM_BUFFER
{
    PUCHAR Address;
    ULONG Physical;
    PMDL Mdl;
} CAM_BUFFER, *PCAM_BUFFER;

/* What one client asked for, in the context of its filter */
typedef struct _CAM_TORCH
{
    ULONGLONG Mode;
    UCHAR Percent;
} CAM_TORCH, *PCAM_TORCH;

/* The controls that tell a program when they are done */
typedef enum _CAM_FOCUS_CONTROL
{
    CamFocusByMode = 0,
    CamFocusByRegion,
    CamFocusControlCount
} CAM_FOCUS_CONTROL;

typedef struct _CAM_FOCUS_ORDER
{
    /* KSCAMERA_EXTENDEDPROP_FOCUS_* and KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_* */
    ULONGLONG Mode;
    BOOLEAN HasRegion;
    KSCAMERA_EXTENDEDPROP_ROI_INFO Region;
    CAM_FOCUS Focus;
} CAM_FOCUS_ORDER, *PCAM_FOCUS_ORDER;

typedef struct _CAM_CAMERA
{
    PCAM_DEVICE Device;
    PCAM_UNIT Unit;
    const CAM_MODE *Modes;
    PKSFILTERFACTORY Factory;
    PKSFILTER_DESCRIPTOR Filter;
    BOOLEAN Found;
    BOOLEAN HasLens;

    CM_PARTIAL_RESOURCE_DESCRIPTOR Line;
    PKINTERRUPT Interrupt;
    KDPC Dpc;
    KEVENT Wake;
    PKTHREAD Thread;
    volatile LONG StopThread;
    volatile LONG NewExposure;
    volatile LONG NewFocus;

    /* The device mutex of the streaming library protects these */
    PKSPIN Pin;
    BOOLEAN Running;
    const CAM_MODE *Mode;
    CAM_TONE Tone;
    /* The last one is for the thread that delivers the picture */
    PCAM_WORK Work;
    PKTHREAD Helpers[CAM_HELPER_COUNT];
    KSEMAPHORE Job;
    KEVENT JobDone;
    volatile LONG StopHelpers;
    volatile LONG HelperNumber;
    volatile LONG NextStrip;
    volatile LONG Pending;
    CAM_RAW Raw;
    PUCHAR Picture;
    CAM_CONTROL Control;
    CAM_BUFFER Buffers[CAM_BUFFER_COUNT];

    /* Protects the members up to LensRuns. The order stays from one stream to the next. */
    FAST_MUTEX FocusLock;
    CAM_FOCUS_ORDER Order;
    /* What a cancelled order returns to */
    CAM_FOCUS_ORDER LastOrder;
    /* The filter that waits for an order to end, and the one whose order counts */
    PKSFILTER FocusUser;
    PKSFILTER FocusOwner;
    CAM_FOCUS_CONTROL FocusControl;
    NTSTATUS FocusResults[CamFocusControlCount];
    /* Changes only under the lock of the device as well */
    BOOLEAN LensRuns;

    /* Protects the members below and the torch of every filter */
    KMUTEX TorchLock;
    PFILE_OBJECT FlashFile;
    PDEVICE_OBJECT FlashDevice;
    /* The filter whose stream runs */
    PKSFILTER FlashUser;

    /* The interrupt lock protects these */
    ULONG Current;
    ULONG Next;
    ULONG Ready;
    ULONG Busy;
    LONGLONG ReadyTime;
    ULONG Frames;
    ULONG Dropped;
    ULONG Errors;

    ULONG Delivered;
    BOOLEAN Gap;
} CAM_CAMERA, *PCAM_CAMERA;

struct _CAM_DEVICE
{
    PKSDEVICE KsDevice;
    BOOLEAN Mapped;
    /* Protects the hardware that both cameras share */
    FAST_MUTEX Lock;
    CAM_HARDWARE Hardware;
    QCOM_SPMI_BLOCK Supplies[CamSupplyCount];
    CAM_CAMERA Cameras[CAM_COUNT];
};

/* resource.c */
NTSTATUS CamMapHardware(_Inout_ PCAM_DEVICE Device, _In_opt_ PCM_RESOURCE_LIST Resources);
VOID CamUnmapHardware(_Inout_ PCAM_DEVICE Device);

/* capture.c */
KDEFERRED_ROUTINE CamFrameDpc;
NTSTATUS CamPrepare(_Inout_ PCAM_CAMERA Camera);
VOID CamUnprepare(_Inout_ PCAM_CAMERA Camera);
NTSTATUS CamStart(_Inout_ PCAM_CAMERA Camera);
VOID CamStop(_Inout_ PCAM_CAMERA Camera);
ULONG CamTakeFrame(_Inout_ PCAM_CAMERA Camera, _Out_ PLONGLONG Time);
VOID CamReturnFrame(_Inout_ PCAM_CAMERA Camera);
VOID CamDrawFrame(_Inout_ PCAM_CAMERA Camera, _In_ ULONG Buffer, _Out_ PUCHAR Picture);

/* stream.c */
NTSTATUS CamBuildFilter(_Inout_ PCAM_CAMERA Camera);
PVOID CamAllocateInBag(_In_ KSOBJECT_BAG Bag, _In_ SIZE_T Size);

/* focus.c */
#define CAM_FOCUS_ITEM_COUNT        1
#define CAM_FOCUS_EVENT_COUNT       2
extern const KSPROPERTY_ITEM CamFocusItems[CAM_FOCUS_ITEM_COUNT];
extern const KSEVENT_ITEM CamFocusEvents[CAM_FOCUS_EVENT_COUNT];
typedef NTSTATUS NTAPI CAM_HANDLER(_In_ PIRP Irp, _In_ PKSIDENTIFIER Request, _Inout_ PVOID Buffer);
CAM_HANDLER CamGetFocusMode, CamSetFocusMode, CamGetFocusState, CamGetRegionLimits, CamGetRegion, CamSetRegion;
VOID CamResetFocus(_Out_ PCAM_FOCUS_ORDER Order);
VOID CamStartFocus(_Inout_ PCAM_CAMERA Camera, _In_ BOOLEAN LensRuns);
VOID CamStopFocus(_Inout_ PCAM_CAMERA Camera);
VOID CamFollowFocus(_Inout_ PCAM_CAMERA Camera);
VOID CamForgetFocusUser(_Inout_ PCAM_CAMERA Camera, _In_ PKSFILTER Filter);

/* torch.c */
extern const KSFILTER_DISPATCH CamTorchDispatch;
extern const KSAUTOMATION_TABLE CamRearControls;
VOID CamOpenFlash(_Inout_ PCAM_CAMERA Camera, _In_ PKSFILTER Filter);
VOID CamCloseFlash(_Inout_ PCAM_CAMERA Camera);
