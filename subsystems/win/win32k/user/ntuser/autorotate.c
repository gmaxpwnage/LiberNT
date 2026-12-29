/*
 * PROJECT:     LiberNT Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Turns the screen with the device
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <win32k.h>
#include "autorotate.h"
DBG_DEFAULT_CHANNEL(UserDisplay);

#define AUTO_ROTATION_KEY L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AutoRotation"
#define AUTO_ROTATION_SENSOR_KEY AUTO_ROTATION_KEY L"\\Sensor"

/* Outside of the session, since another one completes the notification */
typedef struct _AUTO_ROTATION_WATCH
{
    IO_STATUS_BLOCK IoStatus;
    HANDLE Key;
    HANDLE EventHandle;
    PKEVENT Event;
} AUTO_ROTATION_WATCH, *PAUTO_ROTATION_WATCH;

/* The user lock protects all of it */
static BOOLEAN gbSensorPresent;
static BOOLEAN gbDirectionKnown;
static ULONG gulDeviceDirection = DMDO_DEFAULT;
static ULONG gulAppliedPreferences;
static HANDLE ghRotatedForProcess;
static volatile LONG gAutoRotationPending;
static PAUTO_ROTATION_WATCH gpAutoRotationWatch;

static
BOOLEAN
UserIsAutoRotationEnabled(VOID)
{
    HKEY hkey;
    DWORD dwEnable = 1;

    if (!NT_SUCCESS(RegOpenKey(AUTO_ROTATION_KEY, &hkey)))
        return TRUE;
    if (!RegReadDWORD(hkey, L"Enable", &dwEnable))
        dwEnable = 1;
    ZwClose(hkey);
    return dwEnable != 0;
}

static
BOOLEAN
UserStoreAutoRotationEnabled(
    _In_ BOOLEAN Enabled)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(AUTO_ROTATION_KEY);
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"Enable");
    ULONG Value = Enabled;
    HANDLE Key;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, &KeyName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateKey(&Key, KEY_WRITE, &ObjectAttributes, 0, NULL, REG_OPTION_NON_VOLATILE, NULL);
    if (NT_SUCCESS(Status))
    {
        Status = ZwSetValueKey(Key, &ValueName, 0, REG_DWORD, &Value, sizeof(Value));
        ZwClose(Key);
    }
    if (!NT_SUCCESS(Status))
        ERR("Could not store the rotation lock: 0x%lx\n", Status);
    return NT_SUCCESS(Status);
}

/* The sensors report from session 0, and every session has its own win32k data. What they say is gone after a restart. */
static
BOOL
UserStoreSensorValue(
    _In_ PCWSTR Name,
    _In_ ULONG Value)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(AUTO_ROTATION_SENSOR_KEY);
    UNICODE_STRING ValueName;
    HANDLE Key;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, &KeyName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateKey(&Key, KEY_WRITE, &ObjectAttributes, 0, NULL, REG_OPTION_VOLATILE, NULL);
    if (NT_SUCCESS(Status))
    {
        RtlInitUnicodeString(&ValueName, Name);
        Status = ZwSetValueKey(Key, &ValueName, 0, REG_DWORD, &Value, sizeof(Value));
        ZwClose(Key);
    }
    if (!NT_SUCCESS(Status))
    {
        ERR("Could not store what the sensor says: 0x%lx\n", Status);
        SetLastNtError(Status);
    }
    return NT_SUCCESS(Status);
}

static
VOID
UserReadSensor(
    _Out_ PBOOLEAN Present,
    _Out_ PULONG Direction)
{
    HKEY hkey;
    DWORD dwPresent = 0, dwDirection = AUTO_ROTATION_DIRECTIONS;

    if (NT_SUCCESS(RegOpenKey(AUTO_ROTATION_SENSOR_KEY, &hkey)))
    {
        if (!RegReadDWORD(hkey, L"SensorPresent", &dwPresent))
            dwPresent = 0;
        if (!RegReadDWORD(hkey, L"LastOrientation", &dwDirection))
            dwDirection = AUTO_ROTATION_DIRECTIONS;
        ZwClose(hkey);
    }
    *Present = dwPresent != 0;
    *Direction = dwDirection;
}

static
ULONG
UserForegroundPreferences(VOID)
{
    return gptiForeground ? gptiForeground->ppi->AutoRotationPreferences : ORIENTATION_PREFERENCE_NONE;
}

static
ULONG
UserQueryAutoRotationState(VOID)
{
    PMONITOR Monitor = UserGetPrimaryMonitor();
    PGRAPHICS_DEVICE pGraphicsDevice = Monitor ? ((PPDEVOBJ)Monitor->hDev)->pGraphicsDevice : NULL;
    ULONG State, Mode;

    /* TODO: AR_DOCKED and AR_LAPTOP, once SM_SYSTEMDOCKED and SM_CONVERTIBLESLATEMODE are known */
    State = UserAutoRotationState(gbSensorPresent, UserIsAutoRotationEnabled(),
                                  gulRemoteSessionId == PsGetCurrentProcessSessionId(),
                                  UserGetSystemMetrics(SM_CMONITORS), UserForegroundPreferences());
    for (Mode = 0; pGraphicsDevice && Mode < pGraphicsDevice->cDevModes; ++Mode)
    {
        if (pGraphicsDevice->pDevModeList[Mode].pdm->dmDisplayOrientation != DMDO_DEFAULT)
            return State;
    }
    return State | AR_NOT_SUPPORTED;
}

ULONG
UserGetPanelDirection(
    _In_ PPDEVOBJ ppdev)
{
    if (!ppdev->pdmwDev || !(ppdev->pdmwDev->dmFields & DM_DISPLAYORIENTATION))
        return DMDO_DEFAULT;
    ASSERT(ppdev->pdmwDev->dmDisplayOrientation < AUTO_ROTATION_DIRECTIONS);
    return ppdev->pdmwDev->dmDisplayOrientation;
}

/* The desktop thread changes the display, as it does for monitors that come and go */
VOID
UserQueueAutoRotation(VOID)
{
    PUSER_SESSION Session;

    InterlockedExchange(&gAutoRotationPending, 1);
    Session = ReadPointerAcquire((PVOID volatile *)&gpDisplaySession);
    if (Session != NULL)
        UserWakeDesktopThread(Session);
}

VOID
UserAutoRotationForeground(
    _In_opt_ PPROCESSINFO ppi)
{
    /* What somebody chose by hand stays until the device turns or another program wants something else */
    if (gbDirectionKnown && (ppi ? ppi->AutoRotationPreferences : ORIENTATION_PREFERENCE_NONE) != gulAppliedPreferences)
        UserQueueAutoRotation();
}

VOID
co_UserProcessAutoRotation(VOID)
{
    PMONITOR Monitor;
    PPDEVOBJ ppdev;
    UNICODE_STRING ustrDevice;
    WCHAR awcDevice[CCHDEVICENAME];
    DEVMODEW dm;
    ULONG Current, Wanted, Width, Height;
    LONG lResult;

    ASSERT(UserIsEnteredExclusive());
    if (InterlockedExchange(&gAutoRotationPending, 0) == 0 || !gbDirectionKnown)
        return;
    gulAppliedPreferences = UserForegroundPreferences();
    Monitor = UserGetPrimaryMonitor();
    if (!Monitor || (UserQueryAutoRotationState() & ~AR_SUPPRESSED) != AR_ENABLED)
        return;
    ppdev = (PPDEVOBJ)Monitor->hDev;
    if (!ppdev->pdmwDev)
        return;

    Current = UserGetPanelDirection(ppdev);
    Width = ppdev->pdmwDev->dmPelsWidth;
    Height = ppdev->pdmwDev->dmPelsHeight;
    Wanted = UserAutoRotationChoose(gulDeviceDirection, Current, (BOOLEAN)((Current & 1) ? Width > Height : Height > Width),
                                    gulAppliedPreferences);
    ghRotatedForProcess = (Wanted != gulDeviceDirection) ? PsGetProcessId(gptiForeground->ppi->peProcess) : NULL;
    if (Wanted == Current)
        return;

    RtlZeroMemory(&dm, sizeof(dm));
    dm.dmSize = sizeof(dm);
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY | DM_DISPLAYORIENTATION;
    dm.dmPelsWidth = ((Wanted ^ Current) & 1) ? Height : Width;
    dm.dmPelsHeight = ((Wanted ^ Current) & 1) ? Width : Height;
    dm.dmBitsPerPel = ppdev->pdmwDev->dmBitsPerPel;
    dm.dmDisplayFrequency = ppdev->pdmwDev->dmDisplayFrequency;
    dm.dmDisplayOrientation = Wanted;
    RtlStringCchCopyW(awcDevice, _countof(awcDevice), ppdev->pGraphicsDevice->szWinDeviceName);
    RtlInitUnicodeString(&ustrDevice, awcDevice);
    lResult = UserChangeDisplaySettings(&ustrDevice, &dm, 0, NULL);
    if (lResult != DISP_CHANGE_SUCCESSFUL)
        ERR("Could not turn the screen to direction %lu: %ld\n", Wanted, lResult);
}

/* The input thread of the session with the display waits for the event */
PKEVENT
UserWatchAutoRotation(VOID)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(AUTO_ROTATION_KEY);
    PAUTO_ROTATION_WATCH Watch;
    NTSTATUS Status;

    ASSERT(gpAutoRotationWatch == NULL);
    Watch = ExAllocatePoolZero(NonPagedPool, sizeof(*Watch), USERTAG_SYSTEM);
    if (!Watch)
        return NULL;
    InitializeObjectAttributes(&ObjectAttributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateEvent(&Watch->EventHandle, EVENT_ALL_ACCESS, &ObjectAttributes, SynchronizationEvent, FALSE);
    if (NT_SUCCESS(Status))
    {
        Status = ObReferenceObjectByHandle(Watch->EventHandle, EVENT_ALL_ACCESS, *ExEventObjectType, KernelMode,
                                           (PVOID *)&Watch->Event, NULL);
        if (NT_SUCCESS(Status))
        {
            InitializeObjectAttributes(&ObjectAttributes, &KeyName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
            Status = ZwCreateKey(&Watch->Key, KEY_READ, &ObjectAttributes, 0, NULL, REG_OPTION_NON_VOLATILE, NULL);
            if (NT_SUCCESS(Status))
            {
                gpAutoRotationWatch = Watch;
                UserAutoRotationChanged();
                return Watch->Event;
            }
            ObDereferenceObject(Watch->Event);
        }
        ZwClose(Watch->EventHandle);
    }
    ERR("The screen will not turn with the device: 0x%lx\n", Status);
    ExFreePoolWithTag(Watch, USERTAG_SYSTEM);
    return NULL;
}

VOID
UserAutoRotationChanged(VOID)
{
    PAUTO_ROTATION_WATCH Watch = gpAutoRotationWatch;
    BOOLEAN Present, Known;
    ULONG Direction;
    NTSTATUS Status;

    ASSERT(Watch != NULL);
    /* Asked for before reading, so that no change is missed */
    Status = ZwNotifyChangeKey(Watch->Key, Watch->EventHandle, NULL, NULL, &Watch->IoStatus,
                               REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, TRUE, NULL, 0, TRUE);
    if (!NT_SUCCESS(Status))
        ERR("Changes of the device's direction are not seen: 0x%lx\n", Status);
    UserReadSensor(&Present, &Direction);
    Known = Present && Direction < AUTO_ROTATION_DIRECTIONS;

    UserEnterExclusive();
    gbSensorPresent = Present;
    if (Known && (!gbDirectionKnown || Direction != gulDeviceDirection))
    {
        gulDeviceDirection = Direction;
        gbDirectionKnown = TRUE;
        UserQueueAutoRotation();
    }
    gbDirectionKnown = Known;
    UserLeave();
}

static
BOOLEAN
UserMayReportSensors(VOID)
{
    if (SeSinglePrivilegeCheck(RtlConvertUlongToLuid(SE_TCB_PRIVILEGE), UserMode))
        return TRUE;
    EngSetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

/* The direction is the DMDO value that keeps the picture upright */
BOOL
APIENTRY
NtUserAutoRotateScreen(
    _In_ ULONG Direction)
{
    if (!UserMayReportSensors())
        return FALSE;
    if (Direction >= AUTO_ROTATION_DIRECTIONS)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return UserStoreSensorValue(L"LastOrientation", Direction);
}

BOOL
APIENTRY
NtUserSetSensorPresence(
    _In_ BOOL Present)
{
    if (!UserMayReportSensors())
        return FALSE;
    /* A sensor that comes back has yet to say where it points */
    return UserStoreSensorValue(L"LastOrientation", AUTO_ROTATION_DIRECTIONS) &&
           UserStoreSensorValue(L"SensorPresent", Present != FALSE);
}

BOOL
APIENTRY
NtUserSetAutoRotation(
    _In_ BOOL Enable)
{
    PUSER_SESSION Session;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    Session = gpDisplaySession;
    if (!Session || Session->SessionId != PsGetCurrentProcessSessionId() || IntIsJobUiLimited(JOB_OBJECT_UILIMIT_DISPLAYSETTINGS))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
    }
    else if (UserStoreAutoRotationEnabled(Enable != FALSE))
    {
        if (Enable)
            UserQueueAutoRotation();
        Ret = TRUE;
    }
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserGetAutoRotationState(
    _Out_ PAR_STATE State)
{
    ULONG Value;
    BOOL Ret = TRUE;

    UserEnterShared();
    Value = UserQueryAutoRotationState();
    UserLeave();
    _SEH2_TRY
    {
        ProbeForWrite(State, sizeof(*State), sizeof(ULONG));
        *State = (AR_STATE)Value;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        Ret = FALSE;
    }
    _SEH2_END;
    return Ret;
}

BOOL
APIENTRY
NtUserSetDisplayAutoRotationPreferences(
    _In_ ORIENTATION_PREFERENCE Preferences)
{
    PPROCESSINFO ppi;

    if (Preferences & ~AUTO_ROTATION_PREFERENCES)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    UserEnterExclusive();
    ppi = PsGetCurrentProcessWin32Process();
    ASSERT(ppi != NULL);
    ppi->AutoRotationPreferences = Preferences;
    if (gptiForeground && gptiForeground->ppi == ppi)
        UserAutoRotationForeground(ppi);
    UserLeave();
    return TRUE;
}

static
BOOL
UserReturnPreferences(
    _In_ ULONG Value,
    _In_ BOOL TurnedFor,
    _Out_ ORIENTATION_PREFERENCE *Preferences,
    _Out_opt_ PBOOL Rotated)
{
    BOOL Ret = TRUE;

    _SEH2_TRY
    {
        ProbeForWrite(Preferences, sizeof(*Preferences), sizeof(ULONG));
        *Preferences = (ORIENTATION_PREFERENCE)Value;
        if (Rotated)
        {
            ProbeForWrite(Rotated, sizeof(*Rotated), sizeof(ULONG));
            *Rotated = TurnedFor;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        Ret = FALSE;
    }
    _SEH2_END;
    return Ret;
}

BOOL
APIENTRY
NtUserGetDisplayAutoRotationPreferences(
    _Out_ ORIENTATION_PREFERENCE *Preferences)
{
    PPROCESSINFO ppi;
    ULONG Value;

    UserEnterShared();
    ppi = PsGetCurrentProcessWin32Process();
    ASSERT(ppi != NULL);
    Value = ppi->AutoRotationPreferences;
    UserLeave();
    return UserReturnPreferences(Value, FALSE, Preferences, NULL);
}

BOOL
APIENTRY
NtUserGetDisplayAutoRotationPreferencesByProcessId(
    _In_ DWORD ProcessId,
    _Out_ ORIENTATION_PREFERENCE *Preferences,
    _Out_ PBOOL Rotated)
{
    PEPROCESS Process;
    PPROCESSINFO ppi;
    ULONG Value;
    BOOL TurnedFor;

    if (!Rotated || !NT_SUCCESS(PsLookupProcessByProcessId(UlongToHandle(ProcessId), &Process)))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    UserEnterShared();
    ppi = PsGetProcessWin32Process(Process);
    Value = ppi ? ppi->AutoRotationPreferences : ORIENTATION_PREFERENCE_NONE;
    TurnedFor = ghRotatedForProcess == UlongToHandle(ProcessId);
    UserLeave();
    ObDereferenceObject(Process);
    return UserReturnPreferences(Value, TurnedFor, Preferences, Rotated);
}
