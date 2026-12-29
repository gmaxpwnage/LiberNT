/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which part of the picture a tap in the Camera app means
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "base/applications/camera/point.c"
#include <hostcheck.h>

static void CheckFit(LONG AreaWidth, LONG AreaHeight, UINT32 Width, UINT32 Height, LONG Left, LONG Top, LONG Right, LONG Bottom)
{
    RECT Picture;

    FitPicture(AreaWidth, AreaHeight, Width, Height, &Picture);
    HOST_CHECK(Picture.left == Left && Picture.top == Top && Picture.right == Right && Picture.bottom == Bottom);
}

/* The marker is a square around the point, as far as the edges allow */
static void CheckPoints(const RECT *Picture)
{
    LONG Width = Picture->right - Picture->left, Height = Picture->bottom - Picture->top, Size = min(Width, Height) / 5;
    RECT Region, Place;
    POINT Point;

    for (Point.y = Picture->top; Point.y < Picture->bottom; Point.y += 7)
    {
        for (Point.x = Picture->left; Point.x < Picture->right; Point.x += 7)
        {
            HOST_CHECK(PointToRegion(Picture, Point, &Region));
            HOST_CHECK(Region.left >= 0 && Region.top >= 0 && Region.left < Region.right && Region.top < Region.bottom);
            RegionToWindow(Picture, &Region, &Place);
            HOST_CHECK(Place.right - Place.left == Size && Place.bottom - Place.top == Size);
            HOST_CHECK(Place.left >= Picture->left && Place.right <= Picture->right && Place.top >= Picture->top && Place.bottom <= Picture->bottom);
            HOST_CHECK(Point.x >= Place.left && Point.x < Place.right && Point.y >= Place.top && Point.y < Place.bottom);
            if (Place.left > Picture->left && Place.right < Picture->right)
                HOST_CHECK(Point.x - Place.left == Size / 2);
            if (Place.top > Picture->top && Place.bottom < Picture->bottom)
                HOST_CHECK(Point.y - Place.top == Size / 2);
        }
    }
    Point.x = Picture->left - 1; Point.y = Picture->top;
    HOST_CHECK(!PointToRegion(Picture, Point, &Region));
    Point.x = Picture->right;
    HOST_CHECK(!PointToRegion(Picture, Point, &Region));
    Point.x = Picture->left; Point.y = Picture->top - 1;
    HOST_CHECK(!PointToRegion(Picture, Point, &Region));
    Point.y = Picture->bottom;
    HOST_CHECK(!PointToRegion(Picture, Point, &Region));
}

int main(void)
{
    static const RECT Tall = { 0, 100, 1080, 1540 }, Wide = { 50, 0, 690, 480 }, Nothing = { 5, 0, 5, 0 };
    POINT Point = { 5, 0 };
    RECT Region;

    CheckFit(1080, 1640, 1080, 1440, 0, 100, 1080, 1540);
    CheckFit(740, 480, 640, 480, 50, 0, 690, 480);
    CheckFit(500, 0, 640, 480, 250, 0, 250, 0);
    CheckPoints(&Tall);
    CheckPoints(&Wide);
    HOST_CHECK(!PointToRegion(&Nothing, Point, &Region));
    Point.x = 1079; Point.y = 1539;
    HOST_CHECK(PointToRegion(&Tall, Point, &Region) && Region.right == 0x7fffffff && Region.bottom == 0x7fffffff);
    return HOST_CHECK_DONE();
}
