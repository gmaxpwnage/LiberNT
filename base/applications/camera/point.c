/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Where the picture is in the window, and which part of it a tap means
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "point.h"

/* A tap means a square with this share of the shorter side */
#define POINT_SHARE         5
#define REGION_MAX          0x7fffffff

/* As large as possible, in the middle */
void
FitPicture(LONG AreaWidth, LONG AreaHeight, UINT32 Width, UINT32 Height, RECT *Picture)
{
    LONG DrawWidth = AreaWidth, DrawHeight = (LONG)((LONGLONG)AreaWidth * Height / Width);

    if (DrawHeight > AreaHeight)
    {
        DrawHeight = AreaHeight;
        DrawWidth = (LONG)((LONGLONG)AreaHeight * Width / Height);
    }
    Picture->left = (AreaWidth - DrawWidth) / 2;
    Picture->top = (AreaHeight - DrawHeight) / 2;
    Picture->right = Picture->left + DrawWidth;
    Picture->bottom = Picture->top + DrawHeight;
}

/* The square stays inside the picture, so at an edge the point is not its middle */
static void
PointToSide(LONG Point, LONG Length, LONG Size, LONG *First, LONG *Last)
{
    LONG Start = min(max(Point - Size / 2, 0), Length - Size);

    *First = (LONG)(((LONGLONG)Start << 31) / Length);
    *Last = (LONG)min(((LONGLONG)(Start + Size) << 31) / Length, REGION_MAX);
}

BOOL
PointToRegion(const RECT *Picture, POINT Point, RECT *Region)
{
    LONG Width = Picture->right - Picture->left, Height = Picture->bottom - Picture->top, Size = min(Width, Height) / POINT_SHARE;

    if (Point.x < Picture->left || Point.x >= Picture->right || Point.y < Picture->top || Point.y >= Picture->bottom)
        return FALSE;
    PointToSide(Point.x - Picture->left, Width, Size, &Region->left, &Region->right);
    PointToSide(Point.y - Picture->top, Height, Size, &Region->top, &Region->bottom);
    return TRUE;
}

static LONG
RegionToPixel(LONG Start, LONG Length, LONG Value)
{
    return Start + (LONG)(((LONGLONG)Value * Length + 0x40000000) >> 31);
}

void
RegionToWindow(const RECT *Picture, const RECT *Region, RECT *Place)
{
    LONG Width = Picture->right - Picture->left, Height = Picture->bottom - Picture->top;

    Place->left = RegionToPixel(Picture->left, Width, Region->left);
    Place->right = RegionToPixel(Picture->left, Width, Region->right);
    Place->top = RegionToPixel(Picture->top, Height, Region->top);
    Place->bottom = RegionToPixel(Picture->top, Height, Region->bottom);
}
