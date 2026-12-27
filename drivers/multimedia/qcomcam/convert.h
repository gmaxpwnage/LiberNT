/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     From the sensor's samples to an NV12 picture, and the control of exposure and white balance
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define CAM_MAX_COLUMNS             2048
#define CAM_STRIP_ROWS              32
#define CAM_LEVELS                  1024
/* Gains have eight fractional bits */
#define CAM_GAIN_ONE                256

/* Samples of the sensor: rows of red and green, then of green and blue, ten bits each */
typedef struct _CAM_RAW
{
    const UCHAR *Data;
    ULONG LineSize;
    ULONG Width;
    ULONG Height;
    /* To have the picture upright, turn it clockwise by 90 degrees, else by 270 */
    BOOLEAN TurnRight;
} CAM_RAW, *PCAM_RAW;

/* A picture is cut from the middle. Step 2 makes one pixel from two by two samples. */
typedef struct _CAM_MODE
{
    USHORT Width;
    USHORT Height;
    USHORT Step;
} CAM_MODE, *PCAM_MODE;

#define CAM_MODE_SIZE(m)            ((ULONG)(m)->Width * (m)->Height * 3 / 2)

/* Curve and share of each of the two by two samples */
typedef struct _CAM_TONE
{
    USHORT Levels[4][CAM_LEVELS];
} CAM_TONE, *PCAM_TONE;

typedef struct _CAM_WORK
{
    USHORT Lines[3][CAM_MAX_COLUMNS + 4];
    UCHAR Luma[CAM_STRIP_ROWS][CAM_MAX_COLUMNS];
    UCHAR Chroma[CAM_STRIP_ROWS / 2][CAM_MAX_COLUMNS];
} CAM_WORK, *PCAM_WORK;

/* Averages above black over the samples that are not at their limit */
typedef struct _CAM_STATISTICS
{
    ULONG Red;
    ULONG Green;
    ULONG Blue;
    ULONG ClippedPercent;
} CAM_STATISTICS, *PCAM_STATISTICS;

typedef struct _CAM_CONTROL
{
    /* Limits of the sensor */
    ULONG MaxLines;
    ULONG MaxSensorGain;
    /* What the sensor and the conversion shall use */
    ULONG Lines;
    ULONG SensorGain;
    ULONG DigitalGain;
    ULONG RedGain;
    ULONG BlueGain;
    BOOLEAN Settled;
} CAM_CONTROL, *PCAM_CONTROL;

VOID CamMeasure(const CAM_RAW *Raw, PCAM_STATISTICS Statistics);
VOID CamControlStart(PCAM_CONTROL Control, ULONG MaxLines, ULONG MaxSensorGain);
BOOLEAN CamControlStep(PCAM_CONTROL Control, const CAM_STATISTICS *Statistics);
VOID CamSetTone(PCAM_TONE Tone, const CAM_CONTROL *Control);
/* Strips of a picture can be made in any order and at the same time, each with work memory of its own */
ULONG CamStripCount(const CAM_MODE *Mode);
VOID CamConvertStrip(PCAM_WORK Work, const CAM_TONE *Tone, const CAM_RAW *Raw, const CAM_MODE *Mode, ULONG Strip, PUCHAR Picture);
