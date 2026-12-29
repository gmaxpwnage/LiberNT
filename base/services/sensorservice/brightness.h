/*
 * PROJECT:     LiberNT Sensor Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds the display brightness for an amount of ambient light
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define BRIGHTNESS_FIRST_BUCKET     3

/* The default ambient light response of Windows 11. The ranges overlap, so light near an edge does not make the display flicker. */
static const struct
{
    ULONG MinimumLux;
    ULONG MaximumLux;
    LONG Percent;
} BrightnessBuckets[] =
{
    { 0, 10, 10 },
    { 5, 50, 25 },
    { 15, 100, 40 },
    { 60, 300, 55 },
    { 150, 400, 70 },
    { 250, 650, 85 },
    { 350, 2000, 100 },
    { 1000, 7000, 115 },
    { 5000, 10000, 130 }
};

typedef struct _ADAPTIVE_BRIGHTNESS
{
    ULONG Bucket;
    LONG Offset;
} ADAPTIVE_BRIGHTNESS, *PADAPTIVE_BRIGHTNESS;

static inline
VOID
BrightnessReset(
    _Out_ PADAPTIVE_BRIGHTNESS State)
{
    State->Bucket = BRIGHTNESS_FIRST_BUCKET;
    State->Offset = 0;
}

/* Exponent is the power of ten that belongs to Value. */
static inline
ULONG
BrightnessCentilux(
    _In_ LONG Value,
    _In_ LONG Exponent)
{
    ULONGLONG Centilux = Value > 0 ? Value : 0;

    for (Exponent += 2; Exponent < 0; ++Exponent)
        Centilux /= 10;
    for (; Exponent > 0 && Centilux <= MAXULONG; --Exponent)
        Centilux *= 10;
    return Centilux > MAXULONG ? MAXULONG : (ULONG)Centilux;
}

static inline
VOID
BrightnessLight(
    _Inout_ PADAPTIVE_BRIGHTNESS State,
    _In_ ULONG Centilux)
{
    ASSERT(State->Bucket < ARRAYSIZE(BrightnessBuckets));
    while (State->Bucket < ARRAYSIZE(BrightnessBuckets) - 1 && Centilux > BrightnessBuckets[State->Bucket].MaximumLux * 100)
        ++State->Bucket;
    while (State->Bucket > 0 && Centilux < BrightnessBuckets[State->Bucket].MinimumLux * 100)
        --State->Bucket;
}

/* Displays without a brightness in nits have nothing above 100 percent */
static inline
LONG
BrightnessOfBucket(
    _In_ const ADAPTIVE_BRIGHTNESS *State)
{
    ASSERT(State->Bucket < ARRAYSIZE(BrightnessBuckets));
    return min(BrightnessBuckets[State->Bucket].Percent, 100);
}

static inline
UCHAR
BrightnessTarget(
    _In_ const ADAPTIVE_BRIGHTNESS *State)
{
    return (UCHAR)max(0, min(BrightnessOfBucket(State) + State->Offset, 100));
}

/* TODO: INFO_NEEDED: how Windows 11 combines the brightness slider with the ambient light. Here the user's difference is kept. */
static inline
VOID
BrightnessChosen(
    _Inout_ PADAPTIVE_BRIGHTNESS State,
    _In_ UCHAR Percent)
{
    ASSERT(Percent <= 100);
    State->Offset = Percent - BrightnessOfBucket(State);
}
