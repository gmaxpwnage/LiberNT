/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Pictures of the Camera app stay upright on a turned screen, and a tap still means the same part of them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <windef.h>
#include <acpitabl.h>
#include "base/applications/camera/turn.c"
#include "base/applications/camera/point.c"
#include <hostrt.h>

static UINT Turns(ULONG Panel, ULONG Rotation, DWORD Orientation)
{
    ACPI_PLD_V2_BUFFER Location = { 0 };

    Location.Revision = 2;
    Location.Panel = Panel;
    Location.Rotation = Rotation;
    return PictureTurns((const BYTE *)&Location, sizeof(Location), Orientation);
}

static void CheckTurns(void)
{
    ACPI_PLD_V2_BUFFER Location = { 0 };
    DWORD Orientation;

    HOST_CHECK(sizeof(Location) == 20);
    for (Orientation = 0; Orientation < 4; Orientation++)
    {
        HOST_CHECK(Turns(AcpiPldPanelBack, 0, Orientation) == Orientation);
        HOST_CHECK(Turns(AcpiPldPanelFront, 0, Orientation) == (4 - Orientation) % 4);
        HOST_CHECK(Turns(AcpiPldPanelBack, 2, Orientation) == (Orientation + 3) % 4);
        HOST_CHECK(Turns(AcpiPldPanelUnknown, 0, Orientation) == 0);
        HOST_CHECK(Turns(AcpiPldPanelTop, 0, Orientation) == 0);
        Location.Panel = AcpiPldPanelBack;
        HOST_CHECK(PictureTurns((const BYTE *)&Location, 0, Orientation) == 0);
        HOST_CHECK(PictureTurns((const BYTE *)&Location, sizeof(ACPI_PLD_BUFFER), Orientation) == 0);
    }
    HOST_CHECK(Turns(AcpiPldPanelBack, 0, 4) == 0);
}

/* The pixel of the source that a clockwise turn puts at a place */
static UINT32 Expected(UINT32 Width, UINT32 Height, UINT Count, UINT32 X, UINT32 Y)
{
    switch (Count)
    {
        case 1: return (Height - 1 - X) * Width + Y;
        case 2: return (Height - 1 - Y) * Width + Width - 1 - X;
        case 3: return X * Width + Width - 1 - Y;
        default: return Y * Width + X;
    }
}

static void CheckPicture(UINT32 Width, UINT32 Height)
{
    static UINT32 Source[70 * 70], Target[70 * 70 + 1];
    UINT32 Index, X, Y, Columns, Rows, Wrong = 0;
    UINT Count;

    for (Index = 0; Index < Width * Height; Index++)
        Source[Index] = Index;
    for (Count = 0; Count < 4; Count++)
    {
        Columns = Count % 2 ? Height : Width, Rows = Count % 2 ? Width : Height;
        memset(Target, 0xff, sizeof(Target));
        TurnPicture((const BYTE *)Source, Width, Height, Count, (BYTE *)Target);
        for (Y = 0; Y < Rows; Y++)
            for (X = 0; X < Columns; X++)
                Wrong += Target[Y * Columns + X] != Expected(Width, Height, Count, X, Y);
        HOST_CHECK(Target[Width * Height] == 0xffffffff);
    }
    HOST_CHECK(Wrong == 0);
}

/* A tap on the turned picture, sent to the camera, is around the same pixel */
static void CheckTap(void)
{
    static const RECT Sensor = { 0, 0, 1080, 1440 };
    RECT Picture = { 0, 0, 0, 0 }, Region, Back;
    POINT Point, Pixel;
    UINT32 Source;
    UINT Count;

    for (Count = 0; Count < 4; Count++)
    {
        Picture.right = Count % 2 ? 1440 : 1080, Picture.bottom = Count % 2 ? 1080 : 1440;
        for (Point.y = 0; Point.y < Picture.bottom; Point.y += 41)
        {
            for (Point.x = 0; Point.x < Picture.right; Point.x += 37)
            {
                HOST_CHECK(PointToRegion(&Picture, Point, &Region));
                Back = Region;
                TurnRegion(&Region, (4 - Count) % 4);
                HOST_CHECK(Region.left >= 0 && Region.top >= 0 && Region.left < Region.right && Region.top < Region.bottom);
                Source = Expected(1080, 1440, Count, Point.x, Point.y);
                Pixel.x = Source % 1080, Pixel.y = Source / 1080;
                TurnRegion(&Region, Count);
                HOST_CHECK(Region.left == Back.left && Region.top == Back.top && Region.right == Back.right && Region.bottom == Back.bottom);
                TurnRegion(&Region, (4 - Count) % 4);
                RegionToWindow(&Sensor, &Region, &Region);
                HOST_CHECK(Region.right - Region.left == 216 && Region.bottom - Region.top == 216);
                HOST_CHECK(Pixel.x >= Region.left && Pixel.x < Region.right && Pixel.y >= Region.top && Pixel.y < Region.bottom);
            }
        }
    }
}

int main(void)
{
    CheckTurns();
    CheckPicture(1, 1);
    CheckPicture(16, 32);
    CheckPicture(37, 70);
    CheckPicture(70, 5);
    CheckTap();
    return HOST_CHECK_DONE();
}
