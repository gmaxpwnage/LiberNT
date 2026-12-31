/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Camera app stays with its camera while others come and go
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <string.h>
#include "base/applications/camera/list.c"
#include <hostcheck.h>

#define REAR    L"\\\\?\\fdt#qcom_camss#0#{e5323777-f976-4f5b-9b55-b94699c46e44}\\rear"
#define FRONT   L"\\\\?\\fdt#qcom_camss#0#{e5323777-f976-4f5b-9b55-b94699c46e44}\\front"
#define WEBCAM  L"\\\\?\\usb#vid_046d&pid_0825&mi_00#6&1&0&0000#{e5323777-f976-4f5b-9b55-b94699c46e44}\\global"

static CAMERA_LIST List;

static void Fill(LONG Count, const WCHAR *First, const WCHAR *Second, const WCHAR *Third)
{
    const WCHAR *Links[] = { First, Second, Third };
    LONG Index;

    memset(List.Links, 0, sizeof(List.Links));
    for (Index = 0; Index < Count; Index++)
        wcscpy(List.Links[Index], Links[Index]);
    List.Count = Count;
}

int main(void)
{
    /* Nothing is chosen at the start, and nothing can be */
    HOST_CHECK(!ListUpdate(&List) && List.Current == 0);
    HOST_CHECK(!ListChoose(&List, 0) && !List.Chosen[0]);

    Fill(2, REAR, FRONT, NULL);
    HOST_CHECK(!ListUpdate(&List));
    HOST_CHECK(!ListChoose(&List, -1) && !ListChoose(&List, 2) && !List.Chosen[0]);
    HOST_CHECK(ListChoose(&List, 1) && ListUpdate(&List) && List.Current == 1);

    /* A webcam before the others in the list moves them */
    Fill(3, WEBCAM, REAR, FRONT);
    HOST_CHECK(ListUpdate(&List) && List.Current == 2);
    HOST_CHECK(ListChoose(&List, 0) && ListUpdate(&List) && List.Current == 0);

    /* It is pulled out, the choice stays until there is another one */
    Fill(2, REAR, FRONT, NULL);
    HOST_CHECK(!ListUpdate(&List) && List.Current == 0);
    Fill(3, REAR, FRONT, WEBCAM);
    HOST_CHECK(ListUpdate(&List) && List.Current == 2);

    /* Links are the same in any case */
    Fill(1, L"\\\\?\\USB#VID_046D&PID_0825&MI_00#6&1&0&0000#{E5323777-F976-4F5B-9B55-B94699C46E44}\\GLOBAL", NULL, NULL);
    HOST_CHECK(ListUpdate(&List) && List.Current == 0);
    return HOST_CHECK_DONE();
}
