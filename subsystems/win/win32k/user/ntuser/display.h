#pragma once

extern BOOL gbBaseVideo;

NTSTATUS
NTAPI
InitVideo(VOID);

LONG
NTAPI
UserAttachConsole(VOID);

LONG
NTAPI
UserDetachConsole(VOID);

LONG
APIENTRY
UserChangeDisplaySettings(
    PUNICODE_STRING pustrDevice,
    LPDEVMODEW pdm,
    DWORD flags,
    LPVOID lParam);
