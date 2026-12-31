/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     What the window asks of the thread that runs the camera
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include "resource.h"
#include "shot.h"

/* Messages to the window. The camera streams, with other formats: */
#define WM_APP_FORMATS  (WM_APP + 1)
/* CaptureStatus has the string that says why there is no picture */
#define WM_APP_STATUS   (WM_APP + 2)
/* WParam: the photo was saved */
#define WM_APP_PHOTO    (WM_APP + 3)
/* WParam: the screen lights the user, or stops that */
#define WM_APP_LIGHT    (WM_APP + 4)
/* Autofocus moved the lens */
#define WM_APP_FOCUS    (WM_APP + 5)
/* Other cameras than before, the picture goes on */
#define WM_APP_CAMERAS  (WM_APP + 6)

/* The order of the strings from IDS_FOCUS_AUTO on */
typedef enum _FOCUS_MODE
{
    FocusAuto,
    FocusManual,
    FocusPoint
} FOCUS_MODE;

typedef struct _CAPTURE_FOCUS
{
    FOCUS_MODE Mode;
    LONG Value;
    LONG Minimum;
    LONG Maximum;
} CAPTURE_FOCUS;

/* Before any other function */
void CaptureInitialize(void);
/* -1 is the camera or the format that fits best */
BOOL CaptureStart(HWND Window, LONG Camera, LONG Format);
void CaptureStop(void);

/* 0 while there is a picture. The window says when it has seen WM_APP_FORMATS. */
UINT CaptureStatus(void);
void CaptureRunning(void);

/* FALSE after the last one */
BOOL CaptureFormatName(LONG Index, WCHAR *Name, UINT Size);
LONG CaptureCurrentFormat(void);
void CaptureChooseFormat(LONG Index);
BOOL CaptureCameraName(LONG Index, WCHAR *Name, UINT Size);
LONG CaptureCurrentCamera(void);
void CaptureChooseCamera(LONG Index);

FLASH_MODE CaptureFlashMode(void);
void CaptureChooseFlash(FLASH_MODE Mode);

void CaptureRequestPhoto(BOOL Wanted);
void CapturePhotoName(WCHAR *Name, UINT Size);

/* FALSE if the lens cannot move */
BOOL CaptureFocus(CAPTURE_FOCUS *Focus);
void CaptureChooseFocus(FOCUS_MODE Mode, const LONG *Value);
/* FALSE if the point is not in the picture, or the camera cannot focus on one */
BOOL CaptureFocusAt(POINT Point);

/* Where the picture goes in the window */
void CaptureSetArea(const RECT *Area);
/* A DMDO_ value: pictures of the cameras of this device stay upright on a turned screen */
void CaptureSetOrientation(DWORD Orientation);
void CapturePaint(HDC Dc, HBRUSH Around, int MarkerWidth);
