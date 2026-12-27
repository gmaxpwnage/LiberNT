/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     From the sensor's samples to an NV12 picture, and the control of exposure and white balance
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"

/* Both sensors send this for no light */
#define RAW_BLACK                   64
#define RAW_RANGE                   (CAM_LEVELS - 1 - RAW_BLACK)
#define RAW_CLIPPED                 1000

/* Share of a sample in the luma, in 1/65536 of its value: BT.601, the two greens each give half */
#define LUMA_RED                    16829
#define LUMA_GREEN                  16519
#define LUMA_BLUE                   6416
#define LUMA_BLACK                  16

/* Chroma from sums of those shares, in 1/2^20, with 1.4 times the colour that the sensor's filters leave */
#define CHROMA_SHIFT                20
#define U_RED                       (-3317)
#define U_GREEN                     (-3318)
#define U_BLUE                      25788
#define V_RED                       9758
#define V_GREEN                     (-4176)
#define V_BLUE                      (-4080)

/* Mean of the green samples that the exposure control aims at */
#define EXPOSURE_TARGET             140
#define EXPOSURE_CLIPPED_PERCENT    8
#define MIN_LINES                   8
#define MAX_DIGITAL_GAIN            (4 * CAM_GAIN_ONE)
#define MIN_COLOR_GAIN              (CAM_GAIN_ONE + 26)
#define MAX_COLOR_GAIN              (3 * CAM_GAIN_ONE + 128)

#define MEASURE_ROWS                16
#define MEASURE_GROUPS              4

static
ULONG
CamRoot(
    _In_ ULONG Value)
{
    ULONG Bit = 1UL << 30, Root = 0;

    while (Bit > Value)
        Bit >>= 2;
    for (; Bit; Bit >>= 2)
    {
        if (Value >= Root + Bit)
        {
            Value -= Root + Bit;
            Root = (Root >> 1) + Bit;
        }
        else
        {
            Root >>= 1;
        }
    }
    return Root;
}

/* The curve of a display, about x^(1/2.2). Both sides go from 0 to 65535. */
static
ULONG
CamCurve(
    _In_ ULONG Value)
{
    ULONG Half, Quarter, Eighth, Sixteenth, Sixtyfourth, Result;

    ASSERT(Value <= 0xffff);
    Half = CamRoot(Value << 16 | 0xffff);
    Quarter = CamRoot(Half << 16 | 0xffff);
    Eighth = CamRoot(Quarter << 16 | 0xffff);
    Sixteenth = CamRoot(Eighth << 16 | 0xffff);
    Sixtyfourth = CamRoot(CamRoot(Sixteenth << 16 | 0xffff) << 16 | 0xffff);
    Result = (Quarter * Eighth) >> 16;
    Result = (Result * Sixteenth) >> 16;
    Result = (Result * Sixtyfourth) >> 16;
    /* Not steeper than this near black, where the curve would only show noise */
    return min(Result, Value * 8);
}

VOID
CamSetTone(
    _Out_ PCAM_TONE Tone,
    _In_ const CAM_CONTROL *Control)
{
    const ULONG Gains[4] = { Control->RedGain, CAM_GAIN_ONE, CAM_GAIN_ONE, Control->BlueGain };
    static const ULONG Shares[4] = { LUMA_RED, LUMA_GREEN, LUMA_GREEN, LUMA_BLUE };
    ULONG Site, Level, Value, Gain;

    for (Site = 0; Site < 4; ++Site)
    {
        Gain = Gains[Site] * Control->DigitalGain / CAM_GAIN_ONE;
        ASSERT(Gain <= MAX_COLOR_GAIN * MAX_DIGITAL_GAIN / CAM_GAIN_ONE);
        for (Level = 0; Level < CAM_LEVELS; ++Level)
        {
            Value = Level > RAW_BLACK ? (Level - RAW_BLACK) * Gain / 4 * 1024 / RAW_RANGE : 0;
            Value = CamCurve(min(Value, 0xffff));
            /* 255 * 256 * the share */
            Tone->Levels[Site][Level] = (USHORT)(((Value * 255) >> 8) * (Shares[Site] >> 3) >> 13);
        }
    }
}

/* Reads the samples from Column on, a multiple of four */
static
VOID
CamReadLine(
    _In_ const CAM_TONE *Tone,
    _In_ const CAM_RAW *Raw,
    _In_ ULONG Row,
    _In_ ULONG Column,
    _In_ ULONG Count,
    _Out_writes_(Count + 2) PUSHORT Line)
{
    const UCHAR *Data = Raw->Data + Row * Raw->LineSize + Column / 4 * 5;
    const USHORT *Even = Tone->Levels[(Row & 1) * 2], *Odd = Tone->Levels[(Row & 1) * 2 + 1];
    ULONG Index, Low;

    ASSERT(Column % 4 == 0 && Count % 4 == 0 && Column + Count <= Raw->Width);
    for (Index = 0; Index < Count; Index += 4, Data += 5)
    {
        Low = Data[4];
        Line[Index] = Even[Data[0] << 2 | (Low & 3)];
        Line[Index + 1] = Odd[Data[1] << 2 | ((Low >> 2) & 3)];
        Line[Index + 2] = Even[Data[2] << 2 | ((Low >> 4) & 3)];
        Line[Index + 3] = Odd[Data[3] << 2 | (Low >> 6)];
    }
    Line[Count] = Line[Count - 2];
    Line[Count + 1] = Line[Count - 1];
}

static inline
UCHAR
CamClip(
    _In_ LONG Value)
{
    return (UCHAR)min(max(Value, 0), 255);
}

/* Every two by two samples hold all colours, wherever they begin */
static
VOID
CamMakeLuma(
    _In_ const USHORT *First,
    _In_ const USHORT *Second,
    _In_ ULONG Count,
    _In_ ULONG Step,
    _Out_writes_(Count) PUCHAR Luma)
{
    ULONG Index;

    if (Step == 1)
    {
        for (Index = 0; Index < Count; ++Index)
            Luma[Index] = (UCHAR)(LUMA_BLACK + (((ULONG)First[Index] + First[Index + 1] + Second[Index] + Second[Index + 1] + 128) >> 8));
        return;
    }
    for (Index = 0; Index < Count; ++Index)
        Luma[Index] = (UCHAR)(LUMA_BLACK + (((ULONG)First[Index * 2] + First[Index * 2 + 1] + Second[Index * 2] + Second[Index * 2 + 1] + 128) >> 8));
}

static
VOID
CamMakeChroma(
    _In_ const USHORT *First,
    _In_ const USHORT *Second,
    _In_ ULONG Count,
    _In_ ULONG Step,
    _Out_writes_(Count * 2) PUCHAR Chroma)
{
    LONG Red, Green, Blue, Shift = CHROMA_SHIFT, Round;
    ULONG Index;

    if (Step == 2)
        ++Shift;
    Round = (128 << Shift) + (1 << (Shift - 1));
    for (Index = 0; Index < Count; ++Index, First += 2 * Step, Second += 2 * Step)
    {
        Red = First[0];
        Green = First[1] + Second[0];
        Blue = Second[1];
        if (Step == 2)
        {
            Red += First[2];
            Green += First[3] + Second[2];
            Blue += Second[3];
        }
        Chroma[Index * 2] = CamClip((U_RED * Red + U_GREEN * Green + U_BLUE * Blue + Round) >> Shift);
        Chroma[Index * 2 + 1] = CamClip((V_RED * Red + V_GREEN * Green + V_BLUE * Blue + Round) >> Shift);
    }
}

/* Swaps rows and columns of eight by eight bytes; the lowest byte of a value is the first of its row */
static inline
VOID
CamTurnBytes(
    _Inout_updates_(8) ULONG64 *Rows)
{
    static const ULONG64 Masks[3] = { 0x00000000ffffffffULL, 0x0000ffff0000ffffULL, 0x00ff00ff00ff00ffULL };
    ULONG Level, Distance, Row;
    ULONG64 Moved;

    for (Level = 0, Distance = 4; Level < 3; ++Level, Distance >>= 1)
    {
        for (Row = 0; Row < 8; Row = (Row + Distance + 1) & ~Distance)
        {
            Moved = ((Rows[Row] >> (Distance * 8)) ^ Rows[Row + Distance]) & Masks[Level];
            Rows[Row] ^= Moved << (Distance * 8);
            Rows[Row + Distance] ^= Moved;
        }
    }
}

/* The same for four by four pairs */
static inline
VOID
CamTurnPairs(
    _Inout_updates_(4) ULONG64 *Rows)
{
    ULONG64 First = Rows[0], Second = Rows[1], Third = Rows[2], Fourth = Rows[3], Low, High;

    Low = (First & 0x0000ffff0000ffffULL) | (Second & 0x0000ffff0000ffffULL) << 16;
    High = ((First >> 16) & 0x0000ffff0000ffffULL) | (Second & 0xffff0000ffff0000ULL);
    First = (Third & 0x0000ffff0000ffffULL) | (Fourth & 0x0000ffff0000ffffULL) << 16;
    Second = ((Third >> 16) & 0x0000ffff0000ffffULL) | (Fourth & 0xffff0000ffff0000ULL);
    Rows[0] = (Low & 0xffffffff) | First << 32;
    Rows[1] = (High & 0xffffffff) | Second << 32;
    Rows[2] = Low >> 32 | (First & 0xffffffff00000000ULL);
    Rows[3] = High >> 32 | (Second & 0xffffffff00000000ULL);
}

/* The rows of a strip become columns of the picture. Column is the first of them, counted from where the turn puts the first row. */
static
VOID
CamTurnStrip(
    _In_ const CAM_WORK *Work,
    _In_ const CAM_MODE *Mode,
    _In_ BOOLEAN TurnRight,
    _In_ ULONG Column,
    _In_ ULONG Rows,
    _Out_ PUCHAR Picture)
{
    PUCHAR Target, Colors = Picture + (ULONG)Mode->Width * Mode->Height;
    ULONG X, Y, Row, Line, Place;
    ULONG64 Block[8];

    ASSERT(Rows % 8 == 0 && Mode->Height % 8 == 0 && Mode->Width % 8 == 0);
    for (Y = 0; Y < Mode->Height; Y += 8)
    {
        for (X = 0; X < Rows; X += 8)
        {
            Place = TurnRight ? Mode->Width - 8 - Column - X : Column + X;
            for (Row = 0; Row < 8; ++Row)
                RtlCopyMemory(&Block[TurnRight ? 7 - Row : Row], &Work->Luma[X + Row][Y], sizeof(Block[0]));
            CamTurnBytes(Block);
            for (Row = 0; Row < 8; ++Row)
            {
                Line = TurnRight ? Y + Row : Mode->Height - 1 - Y - Row;
                Target = Picture + Line * Mode->Width + Place;
                RtlCopyMemory(Target, &Block[Row], sizeof(Block[0]));
            }
        }
    }
    for (Y = 0; Y < Mode->Height / 2; Y += 4)
    {
        for (X = 0; X < Rows; X += 8)
        {
            Place = TurnRight ? Mode->Width - 8 - Column - X : Column + X;
            for (Row = 0; Row < 4; ++Row)
                RtlCopyMemory(&Block[TurnRight ? 3 - Row : Row], &Work->Chroma[X / 2 + Row][Y * 2], sizeof(Block[0]));
            CamTurnPairs(Block);
            for (Row = 0; Row < 4; ++Row)
            {
                Line = TurnRight ? Y + Row : Mode->Height / 2 - 1 - Y - Row;
                Target = Colors + Line * Mode->Width + Place;
                RtlCopyMemory(Target, &Block[Row], sizeof(Block[0]));
            }
        }
    }
}

ULONG
CamStripCount(
    _In_ const CAM_MODE *Mode)
{
    return (Mode->Width + CAM_STRIP_ROWS - 1) / CAM_STRIP_ROWS;
}

VOID
CamConvertStrip(
    _Inout_ PCAM_WORK Work,
    _In_ const CAM_TONE *Tone,
    _In_ const CAM_RAW *Raw,
    _In_ const CAM_MODE *Mode,
    _In_ ULONG Strip,
    _Out_ PUCHAR Picture)
{
    ULONG Step = Mode->Step, Columns = Mode->Height, Count = Columns * Step, First = Strip * CAM_STRIP_ROWS;
    ULONG Top = ((Raw->Height - Mode->Width * Step) / 2) & ~1UL, Left = ((Raw->Width - Count) / 2) & ~3UL;
    ULONG Row, Rows = min(CAM_STRIP_ROWS, Mode->Width - First), Source;

    ASSERT(Step == 1 || Step == 2);
    ASSERT(Strip < CamStripCount(Mode));
    ASSERT(Mode->Width * Step <= Raw->Height && Count <= Raw->Width && Raw->Width <= CAM_MAX_COLUMNS);
    ASSERT(Count % 4 == 0);
    for (Row = 0; Row < Rows; Row += 2)
    {
        Source = Top + (First + Row) * Step;
        CamReadLine(Tone, Raw, Source, Left, Count, Work->Lines[0]);
        CamReadLine(Tone, Raw, Source + 1, Left, Count, Work->Lines[1]);
        CamMakeLuma(Work->Lines[0], Work->Lines[1], Columns, Step, Work->Luma[Row]);
        /* The last row uses the samples above it again */
        CamReadLine(Tone, Raw, Source + 2 < Raw->Height ? Source + 2 : Source, Left, Count, Work->Lines[2]);
        CamMakeChroma(Work->Lines[0], Work->Lines[1], Columns / 2, Step, Work->Chroma[Row / 2]);
        if (Step == 1)
        {
            CamMakeLuma(Work->Lines[1], Work->Lines[2], Columns, Step, Work->Luma[Row + 1]);
        }
        else
        {
            CamReadLine(Tone, Raw, Source + 3, Left, Count, Work->Lines[1]);
            CamMakeLuma(Work->Lines[2], Work->Lines[1], Columns, Step, Work->Luma[Row + 1]);
        }
    }
    CamTurnStrip(Work, Mode, Raw->TurnRight, First, Rows, Picture);
}

VOID
CamMeasure(
    _In_ const CAM_RAW *Raw,
    _Out_ PCAM_STATISTICS Statistics)
{
    ULONG Row, Group, Red, Green, Blue, Used = 0, Clipped = 0;
    ULONG64 Reds = 0, Greens = 0, Blues = 0;
    const UCHAR *First, *Second;

    for (Row = 0; Row + 1 < Raw->Height; Row += MEASURE_ROWS)
    {
        First = Raw->Data + Row * Raw->LineSize;
        Second = First + Raw->LineSize;
        for (Group = 0; Group < Raw->Width / 4; Group += MEASURE_GROUPS, First += 5 * MEASURE_GROUPS, Second += 5 * MEASURE_GROUPS)
        {
            Red = First[0] << 2;
            Green = (First[1] + Second[0]) << 1;
            Blue = Second[1] << 2;
            if (Red >= RAW_CLIPPED || Green >= RAW_CLIPPED || Blue >= RAW_CLIPPED)
            {
                ++Clipped;
                continue;
            }
            ++Used;
            Reds += Red;
            Greens += Green;
            Blues += Blue;
        }
    }
    Statistics->ClippedPercent = Used + Clipped ? Clipped * 100 / (Used + Clipped) : 0;
    Used = max(Used, 1);
    Statistics->Red = (ULONG)(Reds / Used) > RAW_BLACK ? (ULONG)(Reds / Used) - RAW_BLACK : 0;
    Statistics->Green = (ULONG)(Greens / Used) > RAW_BLACK ? (ULONG)(Greens / Used) - RAW_BLACK : 0;
    Statistics->Blue = (ULONG)(Blues / Used) > RAW_BLACK ? (ULONG)(Blues / Used) - RAW_BLACK : 0;
}

VOID
CamControlStart(
    _Out_ PCAM_CONTROL Control,
    _In_ ULONG MaxLines,
    _In_ ULONG MaxSensorGain)
{
    Control->MaxLines = MaxLines;
    Control->MaxSensorGain = MaxSensorGain;
    Control->Lines = MaxLines / 2;
    Control->SensorGain = 2 * CAM_GAIN_ONE;
    Control->DigitalGain = CAM_GAIN_ONE;
    /* Daylight, until the first measurement */
    Control->RedGain = 2 * CAM_GAIN_ONE;
    Control->BlueGain = 2 * CAM_GAIN_ONE - 64;
    Control->Settled = FALSE;
}

static
ULONG
CamFollowColor(
    _In_ ULONG Gain,
    _In_ ULONG Green,
    _In_ ULONG Color,
    _In_ BOOLEAN Settled)
{
    ULONG Wanted = min(max(Green * CAM_GAIN_ONE / max(Color, 1), MIN_COLOR_GAIN), MAX_COLOR_GAIN);

    return Settled ? (Gain * 7 + Wanted + (Wanted > Gain ? 7 : 0)) / 8 : Wanted;
}

/* Takes the longest exposure before any gain. Returns whether the sensor needs new values. TODO: avoid the flicker of lamps. */
BOOLEAN
CamControlStep(
    _Inout_ PCAM_CONTROL Control,
    _In_ const CAM_STATISTICS *Statistics)
{
    ULONG Level, Target = EXPOSURE_TARGET, Lines = Control->Lines, Gain = Control->SensorGain;
    ULONG64 Product, Wanted;

    /* Without light there is no colour to follow */
    if (Statistics->Green >= 8)
    {
        Control->RedGain = CamFollowColor(Control->RedGain, Statistics->Green, Statistics->Red, Control->Settled);
        Control->BlueGain = CamFollowColor(Control->BlueGain, Statistics->Green, Statistics->Blue, Control->Settled);
    }
    /* What is at its limit counts as such */
    Level = (Statistics->Green * (100 - Statistics->ClippedPercent) + RAW_RANGE * Statistics->ClippedPercent) / 100;
    if (Statistics->ClippedPercent < EXPOSURE_CLIPPED_PERCENT)
        Target += Target / 4;
    Level = min(max(Level, Target / 4), Target * 4);
    Control->Settled = Level * 8 >= Target * 7 && Level * 8 <= Target * 9;
    if (Control->Settled)
        return FALSE;

    Product = (ULONG64)Control->Lines * Control->SensorGain * Control->DigitalGain / CAM_GAIN_ONE;
    Wanted = max(Product * Target / Level, MIN_LINES * CAM_GAIN_ONE);
    Control->Lines = (ULONG)min(Wanted / CAM_GAIN_ONE, Control->MaxLines);
    Control->SensorGain = (ULONG)min(max(Wanted / Control->Lines, CAM_GAIN_ONE), Control->MaxSensorGain);
    Control->DigitalGain = (ULONG)min(max(Wanted * CAM_GAIN_ONE / ((ULONG64)Control->Lines * Control->SensorGain), CAM_GAIN_ONE), MAX_DIGITAL_GAIN);
    return Control->Lines != Lines || Control->SensorGain != Gain;
}
