/*
 * PROJECT:     LiberNT Qualcomm drivers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests for the protected area of the eMMC, and which of them may pass
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

DEFINE_GUID(GUID_DEVINTERFACE_QCOM_PROTECTED_STORAGE, 0x6f0f2f0a, 0x3c1d, 0x4b52, 0x9e, 0x57, 0x21, 0xd4, 0x8a, 0x6b, 0x70, 0xc3);

/* Kernel only: input is QCOM_PROTECTED_REQUEST with the frames behind it, output the answer frames */
#define IOCTL_QCOM_PROTECTED_STORAGE    CTL_CODE(FILE_DEVICE_MASS_STORAGE, 0x8F0, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define QCOM_PROTECTED_FRAME            512
#define QCOM_PROTECTED_ANSWER_LIMIT     48
#define QCOM_PROTECTED_WRITE_FRAMES     2
#define QCOM_PROTECTED_KEEPER_FIRST     0x68
#define QCOM_PROTECTED_KEEPER_LAST      0x97

#define QCOM_PROTECTED_TYPE_COUNTER     2
#define QCOM_PROTECTED_TYPE_WRITE       3
#define QCOM_PROTECTED_TYPE_READ        4
#define QCOM_PROTECTED_TYPE_RESULT      5

typedef struct _QCOM_PROTECTED_REQUEST
{
    ULONG FrameCount;
    ULONG AnswerCount;
    UCHAR Frames[ANYSIZE_ARRAY];
} QCOM_PROTECTED_REQUEST, *PQCOM_PROTECTED_REQUEST;

static inline USHORT
QcomProtectedField(
    _In_reads_(QCOM_PROTECTED_FRAME) const UCHAR *Frame,
    _In_ ULONG Offset)
{
    return (USHORT)((Frame[Offset] << 8) | Frame[Offset + 1]);
}

/*
 * Android shares this area. Reads pass, writes only as the two blocks the secure key keeper changes in its own table.
 * Everything else is refused, above all the key of the area, which can be written only once.
 */
static inline BOOLEAN
QcomProtectedMayPass(
    _In_reads_bytes_(Count * QCOM_PROTECTED_FRAME) const UCHAR *Frames,
    _In_ ULONG Count,
    _In_ BOOLEAN AllowWrites)
{
    USHORT Type, Address;
    ULONG Index;

    if (!Count)
        return FALSE;
    Type = QcomProtectedField(Frames, 510);
    if (Count == 1 && (Type == QCOM_PROTECTED_TYPE_COUNTER || Type == QCOM_PROTECTED_TYPE_READ))
        return TRUE;
    if (!AllowWrites || Count != QCOM_PROTECTED_WRITE_FRAMES)
        return FALSE;
    Address = QcomProtectedField(Frames, 504);
    if (Address < QCOM_PROTECTED_KEEPER_FIRST || Address + QCOM_PROTECTED_WRITE_FRAMES - 1 > QCOM_PROTECTED_KEEPER_LAST)
        return FALSE;
    for (Index = 0; Index < Count; ++Index, Frames += QCOM_PROTECTED_FRAME)
    {
        if (QcomProtectedField(Frames, 510) != QCOM_PROTECTED_TYPE_WRITE || QcomProtectedField(Frames, 506) != Count ||
            QcomProtectedField(Frames, 504) != Address)
        {
            return FALSE;
        }
    }
    return TRUE;
}
