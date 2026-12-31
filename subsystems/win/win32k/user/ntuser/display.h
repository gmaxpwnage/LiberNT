#pragma once

extern BOOL gbBaseVideo;

NTSTATUS
NTAPI
InitVideo(VOID);

BOOL
UserSetDisplayOnDesktop(
    _In_ struct _GRAPHICS_DEVICE *pGraphicsDevice,
    _In_ BOOL bOnDesktop);

VOID
UserFirstDesktopShown(VOID);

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
