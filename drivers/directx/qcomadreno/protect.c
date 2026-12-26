/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Registers that a program's commands cannot reach
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "adreno.h"

#define ADR_PROTECT_ENABLE              0x1
#define ADR_PROTECT_STOP                0x2
#define ADR_PROTECT_LAST_IS_OPEN_ENDED  0x8

#define ADR_PROTECT_WRITES(First, Last) ((First) | (((Last) - (First)) << 18))
#define ADR_PROTECT_ALL(First, Last)    (ADR_PROTECT_WRITES(First, Last) | 0x80000000UL)

/* Whatever OpenGL or the microcode writes between these ranges has to stay out of them */
static const ULONG AdrProtected[] =
{
    ADR_PROTECT_WRITES(0x0000, 0x07ff),     /* RBBM: reset, interrupts, debug trace */
    ADR_PROTECT_WRITES(0x0800, 0x0882),     /* CP: ring, microcode, this table */
    ADR_PROTECT_WRITES(0x08a0, 0x0b83),     /* CP: context switch, register dump */
    ADR_PROTECT_WRITES(0x0c00, 0x0c01),     /* VSC */
    ADR_PROTECT_WRITES(0x0e00, 0x0e11),     /* UCHE: address ranges */
    ADR_PROTECT_WRITES(0x0e13, 0x0e3f),
    ADR_PROTECT_WRITES(0x3000, 0x3fff),     /* VBIF and GBIF */
    ADR_PROTECT_WRITES(0x8601, 0x863f),     /* GRAS */
    ADR_PROTECT_WRITES(0x8e05, 0x8e06),     /* RB */
    ADR_PROTECT_WRITES(0x8e08, 0x8fff),
    ADR_PROTECT_WRITES(0x9601, 0x9601),     /* VPC */
    ADR_PROTECT_WRITES(0x9603, 0x963f),
    ADR_PROTECT_WRITES(0x9e00, 0x9e03),     /* PC */
    ADR_PROTECT_WRITES(0x9e34, 0x9e71),
    ADR_PROTECT_WRITES(0xa601, 0xa63f),     /* VFD */
    ADR_PROTECT_WRITES(0xae01, 0xae02),     /* SP */
    ADR_PROTECT_WRITES(0xae05, 0xae0e),
    ADR_PROTECT_WRITES(0xae10, 0xae7f),
    ADR_PROTECT_WRITES(0xb601, 0xb601),     /* TPL1 */
    ADR_PROTECT_WRITES(0xb603, 0xb604),
    ADR_PROTECT_WRITES(0xb60d, 0xb63f),
    ADR_PROTECT_WRITES(0xbe05, 0xbe3f),     /* HLSQ */
    ADR_PROTECT_ALL(0xc800, 0xd004),        /* HLSQ: other shaders' state */
    ADR_PROTECT_WRITES(0xf400, 0xf8ff),     /* Secure mode */
};

/* Management processor, clocks and power, up to the end */
#define ADR_PROTECT_LAST    ADR_PROTECT_ALL(0x10000, 0x11fff)

C_ASSERT(RTL_NUMBER_OF(AdrProtected) < ADR_PROTECT_SLOTS);

VOID
AdrProtectRegisters(
    _Inout_ PADR_ADAPTER Adapter)
{
    ULONG Index;

    AdrGpuWrite(Adapter, ADR_CP_PROTECT_CNTL,
                ADR_PROTECT_ENABLE | ADR_PROTECT_STOP | ADR_PROTECT_LAST_IS_OPEN_ENDED);
    for (Index = 0; Index < RTL_NUMBER_OF(AdrProtected); ++Index)
        AdrGpuWrite(Adapter, ADR_CP_PROTECT + Index, AdrProtected[Index]);
    AdrGpuWrite(Adapter, ADR_CP_PROTECT + ADR_PROTECT_SLOTS - 1, ADR_PROTECT_LAST);
}
