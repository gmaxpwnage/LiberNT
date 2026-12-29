/*
 * PROJECT:     LiberNT Qualcomm Flash Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Interface between the flash driver and the camera driver
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* Only for the kernel. An open file takes the flash away from flashlight programs until it is closed. */
DEFINE_GUID(GUID_DEVINTERFACE_QCOM_CAMERA_FLASH, 0x6e9a281d, 0x8e14, 0x4b5e, 0x86, 0xdb, 0x41, 0xa2, 0xee, 0xc0, 0x9a, 0x99);

#define QCOM_FLASH_DEFAULT_PERCENT          50

/* An internal device control request with a QCOM_FLASH_TORCH */
#define IOCTL_QCOM_FLASH_SET_TORCH          CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _QCOM_FLASH_TORCH
{
    BOOLEAN On;
    /* 0 is the lowest light, 100 the highest that the LED takes all the time */
    UCHAR Percent;
} QCOM_FLASH_TORCH, *PQCOM_FLASH_TORCH;
