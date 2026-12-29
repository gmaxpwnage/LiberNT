/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Pictures that stay upright while the screen is turned
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <assert.h>
#include <string.h>
#include "turn.h"

/* As ACPI_PLD_PANEL in acpitabl.h, which needs kernel types */
#define PANEL_FRONT     4
#define PANEL_BACK      5
#define REGION_MAX      0x7fffffff
/* Pixels of a tile side; a tile and its target fit into the first cache */
#define TILE            16

UINT
PictureTurns(const BYTE *Location, ULONG Size, DWORD Orientation)
{
    UINT Panel, Rotation, Turns;

    if (Size < LOCATION_BYTES || Orientation > 3)
        return 0;
    Panel = (Location[8] >> 3) & 7;
    Rotation = (Location[14] >> 3) & 15;
    if (Panel != PANEL_FRONT && Panel != PANEL_BACK)
        return 0;
    /* Rotation counts in steps of 45 degrees */
    Turns = (Orientation + 4 - Rotation / 2 % 4) % 4;
    /* The front camera looks at the screen from the other side */
    return Panel == PANEL_FRONT ? (4 - Turns) % 4 : Turns;
}

void
TurnPicture(const BYTE *Source, UINT32 Width, UINT32 Height, UINT Turns, BYTE *Target)
{
    const UINT32 *From = (const UINT32 *)Source, *First;
    UINT32 *To = (UINT32 *)Target;
    INT_PTR Along, Down;
    UINT32 Columns = Turns % 2 ? Height : Width, Rows = Turns % 2 ? Width : Height;
    UINT32 X, Y, Left, Top, Right, Bottom;

    assert(Turns < 4);
    switch (Turns)
    {
        case 1:
            First = From + (SIZE_T)(Height - 1) * Width;
            Along = -(INT_PTR)Width;
            Down = 1;
            break;

        case 2:
            First = From + (SIZE_T)Height * Width - 1;
            Along = -1;
            Down = -(INT_PTR)Width;
            break;

        case 3:
            First = From + Width - 1;
            Along = Width;
            Down = -1;
            break;

        default:
            memcpy(Target, Source, (SIZE_T)Width * Height * sizeof(UINT32));
            return;
    }

    for (Top = 0; Top < Rows; Top = Bottom)
    {
        Bottom = min(Top + TILE, Rows);
        for (Left = 0; Left < Columns; Left = Right)
        {
            Right = min(Left + TILE, Columns);
            for (Y = Top; Y < Bottom; Y++)
            {
                const UINT32 *Pixel = First + (INT_PTR)Y * Down + (INT_PTR)Left * Along;

                for (X = Left; X < Right; X++, Pixel += Along)
                    To[(SIZE_T)Y * Columns + X] = *Pixel;
            }
        }
    }
}

/* The far edge is one unit short of the whole, so that it fits a LONG */
static LONG
FromOtherSide(LONG Value)
{
    if (Value == REGION_MAX)
        return 0;
    return Value ? (LONG)(0x80000000u - (UINT32)Value) : REGION_MAX;
}

void
TurnRegion(RECT *Region, UINT Turns)
{
    RECT Before;

    for (; Turns; Turns--)
    {
        Before = *Region;
        Region->left = FromOtherSide(Before.bottom);
        Region->right = FromOtherSide(Before.top);
        Region->top = Before.left;
        Region->bottom = Before.right;
    }
}
