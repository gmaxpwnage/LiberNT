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

typedef struct _CAM_CAMERA
{
    PCAM_DEVICE Device;
    PCAM_UNIT Unit;
    const CAM_MODE *Modes;
    PKSFILTERFACTORY Factory;
    PKSFILTER_DESCRIPTOR Filter;
    BOOLEAN Found;

    CM_PARTIAL_RESOURCE_DESCRIPTOR Line;
    PKINTERRUPT Interrupt;
    KDPC Dpc;
    KEVENT Wake;
    PKTHREAD Thread;
    volatile LONG StopThread;
    volatile LONG NewExposure;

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
