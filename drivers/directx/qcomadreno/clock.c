/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Clock of the graphics block, which follows its load
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "adreno.h"

#define ADR_BUSY_PERCENT            85
#define ADR_AIM_PERCENT             60
#define ADR_SLICE_MS                10
#define ADR_WINDOW_MS               200

/* The lowest level at which the same work leaves the engine some time to spare */
static
ULONG
AdrChooseLevel(
    _In_ ULONG Level,
    _In_ ULONG Percent)
{
    ULONG Choice = 1;

    while (Choice < ADR_GRAPHICS_LEVELS - 1 &&
           AdrGraphicsLevels[Choice].KiloHertz * ADR_AIM_PERCENT < AdrGraphicsLevels[Level].KiloHertz * Percent)
    {
        ++Choice;
    }
    return Choice;
}

/* Called now and then by one thread, at least ADR_WINDOW_MS after the last work was done. An engine without a pause
 * gets the highest clock at once, everything else is decided by a longer look */
VOID
AdrFollowLoad(
    _Inout_ PADR_ADAPTER Adapter)
{
    ULONG Level = Adapter->Level;
    LARGE_INTEGER Frequency;
    LONGLONG Now, Worked, Slice, Window;
    KIRQL Irql;

    /* The management processor refused a change */
    if (!Level)
        return;
    KeAcquireSpinLock(&Adapter->QueueLock, &Irql);
    AdrMeasure(Adapter);
    Now = Adapter->MeasureTime;
    Worked = Adapter->WorkTime;
    KeReleaseSpinLock(&Adapter->QueueLock, Irql);
    KeQueryPerformanceCounter(&Frequency);

    Slice = Now - Adapter->SliceStart;
    Window = Now - Adapter->WindowStart;
    if (Slice < Frequency.QuadPart * ADR_SLICE_MS / 1000)
        return;
    if ((Worked - Adapter->SliceWork) * 100 >= Slice * ADR_BUSY_PERCENT)
        Level = ADR_GRAPHICS_LEVELS - 1;
    else if (Window >= Frequency.QuadPart * ADR_WINDOW_MS / 1000)
        Level = AdrChooseLevel(Level, (ULONG)((Worked - Adapter->WindowWork) * 100 / Window));
    else
        Window = 0;
    Adapter->SliceStart = Now;
    Adapter->SliceWork = Worked;
    if (!Window)
        return;
    Adapter->WindowStart = Now;
    Adapter->WindowWork = Worked;
    if (Level != Adapter->Level && !NT_SUCCESS(AdrSetLevel(Adapter, Level)))
        Adapter->Level = 0;
}
