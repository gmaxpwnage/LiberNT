/*
 * PROJECT:     LiberNT Qualcomm Venus Video Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Interface of the video decoder for the display driver in user mode
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define QCOM_VENUS_DEVICE_NAME      L"\\Device\\QcomVenus"
#define QCOM_VENUS_DOS_DEVICE_NAME  L"\\DosDevices\\QcomVenus"

/* An open file is one decoder. All calls block. */
#define IOCTL_QCOM_VENUS_QUERY      CTL_CODE(FILE_DEVICE_VIDEO, 0x960, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* QCOM_VENUS_OPEN in, QCOM_VENUS_LAYOUT out. Once per file. */
#define IOCTL_QCOM_VENUS_OPEN       CTL_CODE(FILE_DEVICE_VIDEO, 0x961, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* In: one coded picture, in the order of the stream, with all headers that the codec has (start codes for H.264 and HEVC).
 * Out: the decoded picture, which has the layout from IOCTL_QCOM_VENUS_OPEN. Also pictures that are not shown come back.
 * The length that comes back is PictureBytes, or 2 * FieldBytes when the stream can have interlaced pictures. Then the
 * upper field and the lower one follow each other, in the compressed form that only the GPU can read. For two coded
 * fields of a frame, the input has both.
 * STATUS_NO_DATA_DETECTED: the input was too damaged for a picture. The decoder goes on with the next one. */
#define IOCTL_QCOM_VENUS_DECODE     CTL_CODE(FILE_DEVICE_VIDEO, 0x962, METHOD_OUT_DIRECT, FILE_ANY_ACCESS)

/* Values of Codec, and bits of the codec masks */
#define QCOM_VENUS_H264             0x0002
#define QCOM_VENUS_MPEG2            0x0010
#define QCOM_VENUS_VP8              0x1000
#define QCOM_VENUS_HEVC             0x2000
#define QCOM_VENUS_VP9              0x4000

typedef struct _QCOM_VENUS_QUERY
{
    /* None without firmware */
    ULONG Codecs;
    /* Those that also decode 10 bits per sample */
    ULONG TenBitCodecs;
    ULONG MaximumWidth;
    ULONG MaximumHeight;
    ULONG Sessions;
    /* Of the firmware, empty until the first decoder was opened */
    CHAR Version[128];
} QCOM_VENUS_QUERY, *PQCOM_VENUS_QUERY;

typedef struct _QCOM_VENUS_OPEN
{
    ULONG Codec;
    ULONG Width;
    ULONG Height;
    ULONG BitsPerSample;
} QCOM_VENUS_OPEN, *PQCOM_VENUS_OPEN;

/* NV12 or P010 */
typedef struct _QCOM_VENUS_LAYOUT
{
    ULONG Pitch;
    ULONG ChromaOffset;
    ULONG PictureBytes;
    /* For H.264, otherwise 0. Always more than half of PictureBytes. */
    ULONG FieldBytes;
    ULONG FieldChromaOffset;
    /* The longest coded picture */
    ULONG InputBytes;
} QCOM_VENUS_LAYOUT, *PQCOM_VENUS_LAYOUT;
