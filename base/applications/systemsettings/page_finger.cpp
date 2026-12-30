/*
 * PROJECT:     LiberNT Settings
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Fingerprints on the sign-in options page
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "settings.h"
#include <winbio.h>
#include <winbio_err.h>

namespace
{

class Session
{
public:
    Session() : m_Handle(0)
    {
        Status = WinBioOpenSession(WINBIO_TYPE_FINGERPRINT, WINBIO_POOL_SYSTEM, WINBIO_FLAG_DEFAULT, NULL, 0,
                                   WINBIO_DB_DEFAULT, &m_Handle);
    }

    ~Session()
    {
        if (m_Handle)
            WinBioCloseSession(m_Handle);
    }

    operator WINBIO_SESSION_HANDLE() const
    {
        return m_Handle;
    }

    HRESULT Status;

private:
    Session(const Session &);
    Session &operator=(const Session &);

    WINBIO_SESSION_HANDLE m_Handle;
};

struct Enrollment
{
    WINBIO_SESSION_HANDLE Handle;
    WINBIO_BIOMETRIC_SUBTYPE Finger;
    volatile LONG Stop;
    volatile LONG Touches;
    volatile LONG Percent;
    volatile LONG Last;
    volatile LONG Done;
    HRESULT Status;
    LONG Shown;
    std::wstring Hint, Poor;
};

}

static bool
CurrentIdentity(WINBIO_IDENTITY &identity)
{
    BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    TOKEN_USER *user = reinterpret_cast<TOKEN_USER *>(buffer);
    DWORD size = sizeof(buffer);
    HANDLE token;
    BOOL known;

    ZeroMemory(&identity, sizeof(identity));
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    known = GetTokenInformation(token, TokenUser, user, size, &size);
    CloseHandle(token);
    if (!known)
        return false;
    identity.Type = WINBIO_ID_TYPE_SID;
    identity.Value.AccountSid.Size = GetLengthSid(user->User.Sid);
    return CopySid(sizeof(identity.Value.AccountSid.Data), identity.Value.AccountSid.Data, user->User.Sid) != FALSE;
}

static bool
SensorPresent()
{
    WINBIO_UNIT_SCHEMA *units = NULL;
    SIZE_T count = 0;
    BOOLEAN enabled;
    WINBIO_SETTING_SOURCE_TYPE source;

    WinBioGetLogonSetting(&enabled, &source);
    if (enabled)
        WinBioGetEnabledSetting(&enabled, &source);
    if (!enabled || FAILED(WinBioEnumBiometricUnits(WINBIO_TYPE_FINGERPRINT, &units, &count)))
        return false;
    if (units)
        WinBioFree(units);
    return count != 0;
}

static std::vector<WINBIO_BIOMETRIC_SUBTYPE>
EnrolledFingers(const Session &session)
{
    std::vector<WINBIO_BIOMETRIC_SUBTYPE> fingers;
    WINBIO_BIOMETRIC_SUBTYPE *list = NULL;
    WINBIO_IDENTITY identity;
    SIZE_T count = 0;

    if (SUCCEEDED(session.Status) && CurrentIdentity(identity) &&
        SUCCEEDED(WinBioEnumEnrollments(session, 1, &identity, &list, &count)) && list)
    {
        fingers.assign(list, list + count);
        WinBioFree(list);
    }
    return fingers;
}

static UINT
ProblemText(HRESULT status)
{
    if (status == WINBIO_E_DUPLICATE_TEMPLATE)
        return IDS_FINGER_DUPLICATE;
    if (status == WINBIO_E_DATABASE_FULL)
        return IDS_FINGER_FULL;
    return IDS_FINGER_FAILED;
}

static DWORD WINAPI
EnrollThread(PVOID parameter)
{
    Enrollment *work = static_cast<Enrollment *>(parameter);
    WINBIO_EXTENDED_ENROLLMENT_STATUS *progress;
    WINBIO_REJECT_DETAIL reject;
    HRESULT status;
    SIZE_T size;

    status = WinBioEnrollBegin(work->Handle, work->Finger, 1);
    if (SUCCEEDED(status))
    {
        do
        {
            if (work->Stop)
            {
                status = WINBIO_E_CANCELED;
                break;
            }
            status = WinBioEnrollCapture(work->Handle, &reject);
            if (SUCCEEDED(WinBioGetProperty(work->Handle, WINBIO_PROPERTY_TYPE_UNIT,
                                            WINBIO_PROPERTY_EXTENDED_ENROLLMENT_STATUS, 1, NULL,
                                            WINBIO_SUBTYPE_NO_INFORMATION, reinterpret_cast<PVOID *>(&progress),
                                            &size)))
            {
                InterlockedExchange(&work->Percent, progress->PercentComplete);
                WinBioFree(progress);
            }
            InterlockedExchange(&work->Last, status);
            InterlockedIncrement(&work->Touches);
        } while (status == WINBIO_I_MORE_DATA || status == WINBIO_E_BAD_CAPTURE);
        if (SUCCEEDED(status))
            status = WinBioEnrollCommit(work->Handle, NULL, NULL);
        else
            WinBioEnrollDiscard(work->Handle);
    }
    work->Status = status;
    InterlockedExchange(&work->Done, TRUE);
    return 0;
}

static HRESULT CALLBACK
EnrollCallback(HWND dialog, UINT message, WPARAM, LPARAM, LONG_PTR data)
{
    Enrollment *work = reinterpret_cast<Enrollment *>(data);
    LONG touches;

    if (message != TDN_TIMER)
        return S_OK;
    if (work->Done)
    {
        SendMessageW(dialog, TDM_CLICK_BUTTON, IDCANCEL, 0);
        return S_OK;
    }
    touches = work->Touches;
    if (touches == work->Shown)
        return S_OK;
    work->Shown = touches;
    SendMessageW(dialog, TDM_SET_PROGRESS_BAR_POS, work->Percent, 0);
    SendMessageW(dialog, TDM_SET_ELEMENT_TEXT, TDE_CONTENT,
                 reinterpret_cast<LPARAM>((work->Last == WINBIO_E_BAD_CAPTURE ? work->Poor : work->Hint).c_str()));
    return S_OK;
}

static HRESULT
EnrollFinger(HWND owner, const Session &session, WINBIO_BIOMETRIC_SUBTYPE finger)
{
    TASKDIALOGCONFIG config = { sizeof(config) };
    std::wstring title = Str(IDS_FINGER_TITLE), heading = Str(IDS_FINGER_TOUCH);
    Enrollment work = {};
    HANDLE thread;
    HRESULT shown;

    work.Handle = session;
    work.Finger = finger;
    work.Hint = Str(IDS_FINGER_TOUCH_TEXT);
    work.Poor = Str(IDS_FINGER_POOR);
    thread = CreateThread(NULL, 0, EnrollThread, &work, 0, NULL);
    if (!thread)
        return HRESULT_FROM_WIN32(GetLastError());
    config.hwndParent = owner;
    config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION | TDF_SHOW_PROGRESS_BAR |
                     TDF_CALLBACK_TIMER;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.pszWindowTitle = title.c_str();
    config.pszMainInstruction = heading.c_str();
    config.pszContent = work.Hint.c_str();
    config.pfCallback = EnrollCallback;
    config.lpCallbackData = reinterpret_cast<LONG_PTR>(&work);
    shown = TaskDialogIndirect(&config, NULL, NULL, NULL);
    InterlockedExchange(&work.Stop, TRUE);
    /* A cancel only reaches a call that has already begun */
    do
        WinBioCancel(session);
    while (WaitForSingleObject(thread, 50) == WAIT_TIMEOUT);
    CloseHandle(thread);
    return FAILED(shown) && FAILED(work.Status) ? shown : work.Status;
}

static bool
AskAnother(HWND owner)
{
    TASKDIALOGCONFIG config = { sizeof(config) };
    std::wstring title = Str(IDS_FINGER_TITLE), heading = Str(IDS_FINGER_DONE), text = Str(IDS_FINGER_DONE_TEXT),
                 another = Str(IDS_FINGER_ANOTHER);
    TASKDIALOG_BUTTON button = { IDYES, another.c_str() };
    int pressed = IDOK;

    config.hwndParent = owner;
    config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
    config.dwCommonButtons = TDCBF_OK_BUTTON;
    config.pszWindowTitle = title.c_str();
    config.pszMainInstruction = heading.c_str();
    config.pszContent = text.c_str();
    config.cButtons = 1;
    config.pButtons = &button;
    config.nDefaultButton = IDOK;
    return SUCCEEDED(TaskDialogIndirect(&config, &pressed, NULL, NULL)) && pressed == IDYES;
}

static WINBIO_BIOMETRIC_SUBTYPE
FreeFinger(const std::vector<WINBIO_BIOMETRIC_SUBTYPE> &fingers)
{
    for (int finger = WINBIO_FINGER_UNSPECIFIED_POS_01; finger <= WINBIO_FINGER_UNSPECIFIED_POS_10; finger++)
        if (std::find(fingers.begin(), fingers.end(), (WINBIO_BIOMETRIC_SUBTYPE)finger) == fingers.end())
            return (WINBIO_BIOMETRIC_SUBTYPE)finger;
    return WINBIO_SUBTYPE_NO_INFORMATION;
}

static void
SetUpFingers(HWND owner, const std::wstring &user)
{
    std::wstring password;
    WINBIO_IDENTITY identity;
    HANDLE token;
    HRESULT status;
    bool another = true;

    if (IsPasswordBlank(user))
    {
        ShowPasswordProblem(owner, IDS_FINGER_NEEDS_PASSWORD);
        return;
    }
    if (!CurrentIdentity(identity) ||
        !InputBox(owner, Str(IDS_FINGER_TITLE), Str(IDS_FINGER_PASSWORD), password, true))
        return;
    if (!LogonUserW(user.c_str(), L".", password.c_str(), LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, &token))
    {
        DWORD error = GetLastError();

        if (!password.empty())
            SecureZeroMemory(&password[0], password.length() * sizeof(WCHAR));
        if (error == ERROR_LOGON_FAILURE)
            ShowPasswordProblem(owner, IDS_PASSWORD_INCORRECT);
        else
            ShowError(owner, error);
        return;
    }
    CloseHandle(token);
    while (another)
    {
        Session session;
        WINBIO_BIOMETRIC_SUBTYPE finger = FreeFinger(EnrolledFingers(session));

        another = false;
        status = session.Status;
        if (SUCCEEDED(status) && finger == WINBIO_SUBTYPE_NO_INFORMATION)
            status = WINBIO_E_DATABASE_FULL;
        if (SUCCEEDED(status))
            status = EnrollFinger(owner, session, finger);
        if (SUCCEEDED(status))
        {
            status = WinBioSetCredential(WINBIO_CREDENTIAL_PASSWORD, reinterpret_cast<PUCHAR>(&password[0]),
                                         (password.length() + 1) * sizeof(WCHAR), WINBIO_PASSWORD_GENERIC);
            if (FAILED(status))
                WinBioDeleteTemplate(session, 1, &identity, finger);
        }
        if (SUCCEEDED(status))
            another = AskAnother(owner);
        else if (status != WINBIO_E_CANCELED)
            ShowPasswordProblem(owner, ProblemText(status));
    }
    SecureZeroMemory(&password[0], password.length() * sizeof(WCHAR));
}

static void
RemoveFingers(HWND owner)
{
    WINBIO_IDENTITY identity;
    HRESULT status;

    if (!Confirm(owner, Str(IDS_FINGER_REMOVE), Str(IDS_FINGER_REMOVE_TEXT), Str(IDS_REMOVE)))
        return;
    Session session;
    status = session.Status;
    if (SUCCEEDED(status) && CurrentIdentity(identity))
        status = WinBioDeleteTemplate(session, 1, &identity, WINBIO_SUBTYPE_ANY);
    if (FAILED(status))
        ShowPasswordProblem(owner, IDS_FINGER_FAILED);
}

void
AddFingerRows(PageBuilder &page, const std::wstring &user)
{
    SettingsHost *host = page.Host;
    bool present = !page.Indexing && SensorPresent();
    size_t count = 0;

    if (present)
    {
        Session session;
        count = EnrolledFingers(session).size();
    }
    page.Group(Str(IDS_FINGER_GROUP));
    page.Button(Str(IDS_FINGER_TITLE),
                !present && !page.Indexing ? Str(IDS_FINGER_MISSING) :
                count ? Format(IDS_FINGER_COUNT, (UINT)count) : Str(IDS_FINGER_DESC),
                L"fingerprint_20_regular", Str(count ? IDS_FINGER_ADD : IDS_FINGER_SETUP),
                [host, user](int)
                {
                    SetUpFingers(host->Window(), user);
                    host->Refresh();
                }).Enabled = present;
    if (count)
        page.Button(Str(IDS_FINGER_REMOVE), std::wstring(), L"delete_20_regular", Str(IDS_REMOVE),
                    [host](int)
                    {
                        RemoveFingers(host->Window());
                        host->Refresh();
                    });
}
