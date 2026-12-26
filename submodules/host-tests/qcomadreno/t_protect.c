/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A program's commands reach the drawing registers of an Adreno 615 and none that control it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#include "drivers/directx/qcomadreno/protect.c"
#include <hostrt.h>

typedef struct _RANGE
{
    ULONG First;
    ULONG Last;
} RANGE;

/* Seen in the command streams of Mesa's OpenGL driver, rounded up to whole blocks of drawing state */
static const RANGE Drawing[] =
{
    { 0x0c02, 0x0c97 }, { 0x0e12, 0x0e12 }, { 0x8000, 0x8600 }, { 0x8800, 0x8e01 }, { 0x8e04, 0x8e04 },
    { 0x8e07, 0x8e07 }, { 0x9000, 0x9600 }, { 0x9602, 0x9602 }, { 0x9800, 0x9dff }, { 0x9e08, 0x9e09 },
    { 0x9e72, 0x9e72 }, { 0xa000, 0xa5ff }, { 0xa800, 0xae00 }, { 0xae03, 0xae04 }, { 0xae0f, 0xae0f },
    { 0xb000, 0xb600 }, { 0xb602, 0xb602 }, { 0xb605, 0xb605 }, { 0xb608, 0xb60c }, { 0xb800, 0xbe01 },
    { 0xbe04, 0xbe04 }
};

/* Written by the microcode while it carries out draws and events */
static const RANGE Microcode[] =
{
    { 0x0883, 0x088a }, { 0x9840, 0x9842 }, { 0x9880, 0x9880 }, { 0x9c00, 0x9c00 }, { 0x9e04, 0x9e1c },
    { 0xb820, 0xb823 }, { 0xb9a0, 0xb9a3 }, { 0xbb00, 0xbb02 }, { 0xbd80, 0xbd80 }, { 0xd600, 0xd601 },
    { 0xd700, 0xd701 }
};

/* Queries read the pipeline statistics, the time and the visibility streams' sizes */
static const RANGE Readable[] = { { 0x0540, 0x0555 }, { 0x0980, 0x0981 }, { 0x0c38, 0x0c57 } };

static const RANGE Control[] =
{
    { 0x0010, 0x0016 }, { 0x001f, 0x001f }, { 0x0037, 0x0043 }, { 0x0500, 0x0500 }, { 0x05ff, 0x0685 },
    { 0x0800, 0x0808 }, { 0x0830, 0x0831 }, { 0x0842, 0x0842 }, { 0x084f, 0x086f }, { 0x08a0, 0x08ab },
    { 0x08c1, 0x08c3 }, { 0x0900, 0x0903 }, { 0x098d, 0x098d }, { 0x0c01, 0x0c01 }, { 0x0e00, 0x0e0e },
    { 0x0e17, 0x0e19 }, { 0x3000, 0x3001 }, { 0x3c00, 0x3cd1 }, { 0x8601, 0x8601 }, { 0x8e05, 0x8e05 },
    { 0x8e08, 0x8e08 }, { 0x8e50, 0x8e51 }, { 0x9601, 0x9601 }, { 0x9634, 0x9635 }, { 0x9e00, 0x9e01 },
    { 0xa601, 0xa601 }, { 0xae01, 0xae02 }, { 0xae52, 0xae52 }, { 0xb601, 0xb601 }, { 0xb604, 0xb604 },
    { 0xbe05, 0xbe05 }, { 0xbe22, 0xbe22 }, { 0xc800, 0xc800 }, { 0xd000, 0xd000 }, { 0xf400, 0xf400 },
    { 0xf800, 0xf810 }, { 0x18400, 0x1842f }, { 0x1a800, 0x3ffff }
};

static ULONG Registers[ADR_CP_PROTECT + ADR_PROTECT_SLOTS];

/* What the command processor does with the table: bit 31 covers reads too, and the last slot has no end */
static BOOLEAN Blocked(ULONG Register, BOOLEAN Read)
{
    ULONG Slot, Entry, First;

    for (Slot = 0; Slot < ADR_PROTECT_SLOTS; ++Slot)
    {
        Entry = Registers[ADR_CP_PROTECT + Slot];
        First = Entry & 0x3ffff;
        if (Entry && Register >= First && (Slot == ADR_PROTECT_SLOTS - 1 || Register <= First + ((Entry >> 18) & 0x1fff)) &&
            (!Read || (Entry & 0x80000000)))
        {
            return TRUE;
        }
    }
    return FALSE;
}

static VOID Check(const RANGE *Range, ULONG Count, BOOLEAN Read, BOOLEAN Expected, PCSTR Message)
{
    ULONG Register, Wrong = 0;

    for (; Count--; ++Range)
    {
        for (Register = Range->First; Register <= Range->Last; ++Register)
            Wrong += Blocked(Register, Read) != Expected;
    }
    HOST_CHECK_MSG(!Wrong, Message);
}

int main(void)
{
    ADR_ADAPTER Adapter = { 0 };

    Adapter.Gpu.Base = (PUCHAR)Registers;
    Adapter.Gpu.Size = sizeof(Registers);
    AdrProtectRegisters(&Adapter);
    HOST_CHECK(Registers[ADR_CP_PROTECT_CNTL] == 0xb);
    HOST_CHECK_MSG(Blocked(0x7ff, FALSE) && !Blocked(0x883, FALSE), "the ranges end in the wrong place");
    Check(Drawing, RTL_NUMBER_OF(Drawing), FALSE, FALSE, "a drawing register is blocked");
    Check(Microcode, RTL_NUMBER_OF(Microcode), FALSE, FALSE, "a register that the microcode writes is blocked");
    Check(Readable, RTL_NUMBER_OF(Readable), TRUE, FALSE, "a register that queries read is hidden");
    Check(Control, RTL_NUMBER_OF(Control), FALSE, TRUE, "a control register can be written");
    HOST_CHECK_MSG(Blocked(0x1f400, TRUE) && Blocked(0xc800, TRUE), "the management processor can be read");
    return HOST_CHECK_DONE();
}
