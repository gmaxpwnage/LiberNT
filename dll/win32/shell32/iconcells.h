/*
 * PROJECT:     LiberNT Shell
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Cells that the icons of a view occupy
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

static inline BOOL IconCellsOverlap(POINT first, POINT second, SIZE cell)
{
    return abs(first.x - second.x) < cell.cx && abs(first.y - second.y) < cell.cy;
}

static inline BOOL IconCellFits(const RECT *areas, UINT count, POINT corner, SIZE cell)
{
    for (UINT i = 0; i < count; ++i)
    {
        if (corner.x >= areas[i].left && corner.y >= areas[i].top &&
            corner.x + cell.cx <= areas[i].right && corner.y + cell.cy <= areas[i].bottom)
        {
            return TRUE;
        }
    }
    return FALSE;
}

/* The first free cell in the order of arrangement. A view that cannot scroll keeps icons without a free cell in its
 * last one, where they can still be reached. */
template<typename IS_FREE>
static POINT FindFreeIconCell(const RECT &area, SIZE cell, BOOL alignLeft, BOOL canScroll, INT iconCount, IS_FREE isFree)
{
    const INT columns = max(1, (INT)((area.right - area.left) / cell.cx));
    const INT rows = max(1, (INT)((area.bottom - area.top) / cell.cy));
    const INT lines = alignLeft ? rows : columns;
    /* An icon that is not on the grid covers up to four cells */
    const INT slots = canScroll ? iconCount * 4 + 1 : columns * rows;
    POINT corner = { area.left, area.top };

    for (INT slot = 0; slot < slots; ++slot)
    {
        const INT major = slot / lines, minor = slot % lines;

        corner.x = area.left + (alignLeft ? major : minor) * cell.cx;
        corner.y = area.top + (alignLeft ? minor : major) * cell.cy;
        if (isFree(corner))
            break;
    }
    return corner;
}
