/*
 * PROJECT:     LiberNT Windows Biometric Service client library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Ask the user for a finger on behalf of a program
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <commctrl.h>
#include <strsafe.h>
#include <winbio_err.h>
#include <libernt/libs/wbioclient/consent.h>

#define TEXT_LIMIT                  256
#define CONTENT_LIMIT               1024

typedef HRESULT (WINAPI *TASK_DIALOG)(const TASKDIALOGCONFIG *, int *, int *, BOOL *);

typedef struct _QUESTION
{
    HINSTANCE Module;
    PCWSTR Message;
    WBIO_SESSION Session;
    WBIO_SID User;
    BOOLEAN Waiting;
    HRESULT Status;
    WCHAR Content[CONTENT_LIMIT];
} QUESTION, *PQUESTION;

static
HRESULT
GetProcessUser(
    _Out_ WBIO_SID *User)
{
    union
    {
        TOKEN_USER User;
        UCHAR Bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } Buffer;
    DWORD Size = sizeof(Buffer);
    HANDLE Token;
    BOOL Known;

    ZeroMemory(User, sizeof(*User));
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return HRESULT_FROM_WIN32(GetLastError());
    Known = GetTokenInformation(Token, TokenUser, &Buffer, Size, &Size);
    CloseHandle(Token);
    if (!Known || !CopySid(sizeof(User->Data), User->Data, Buffer.User.User.Sid))
        return HRESULT_FROM_WIN32(GetLastError());
    User->Size = GetLengthSid(User->Data);
    return S_OK;
}

static
HRESULT
Open(
    _Out_ WBIO_SID *User,
    _Out_opt_ WBIO_SESSION *Session)
{
    RPC_BINDING_HANDLE Binding;
    WBIO_SENSOR Sensor;
    HRESULT Status;
    BYTE Set = FALSE;

    if (Session)
        *Session = NULL;
    Status = GetProcessUser(User);
    if (FAILED(Status))
        return Status;
    if (GetSystemMetrics(SM_REMOTESESSION))
        return WINBIO_E_SENSOR_UNAVAILABLE;
    Status = WbioConnect(&Binding);
    if (FAILED(Status))
        return Status;
    WBIO_CALL(Status, WbioGetSensor(Binding, &Sensor));
    if (SUCCEEDED(Status))
        WBIO_CALL(Status, WbioGetCredential(Binding, User, &Set));
    if (SUCCEEDED(Status) && !Set)
        Status = WINBIO_E_CRED_PROV_NO_CREDENTIAL;
    if (SUCCEEDED(Status) && Session)
        WBIO_CALL(Status, WbioOpenSession(Binding, Session));
    RpcBindingFree(&Binding);
    return Status == WBIO_NO_SERVICE ? WINBIO_E_SENSOR_UNAVAILABLE : Status;
}

HRESULT
WbioCheckConsent(VOID)
{
    WBIO_SID User;

    return Open(&User, NULL);
}

VOID
WbioEndConsent(
    _Inout_ WBIO_SESSION *Session)
{
    HRESULT Status;

    if (!*Session)
        return;
    WBIO_CALL(Status, WbioCloseSession(Session));
    if (FAILED(Status))
        RpcSsDestroyClientContext(Session);
}

static
VOID
MakeContent(
    _Inout_ PQUESTION Question,
    _In_ UINT Id)
{
    WCHAR Text[TEXT_LIMIT];

    LoadStringW(Question->Module, Id, Text, ARRAYSIZE(Text));
    if (Question->Message && *Question->Message)
        StringCchPrintfW(Question->Content, ARRAYSIZE(Question->Content), L"%.700s\n\n%s", Question->Message, Text);
    else
        StringCchCopyW(Question->Content, ARRAYSIZE(Question->Content), Text);
}

/* S_FALSE while there is no answer yet. Text is what to tell the user before the next touch. */
static
HRESULT
Look(
    _Inout_ PQUESTION Question,
    _In_ WBIO_FOCUS Focus,
    _Out_ PUINT Text)
{
    WBIO_TOUCH Touch;
    HRESULT Status;

    *Text = 0;
    if (!Question->Waiting)
    {
        WBIO_CALL(Status, WbioStart(Question->Session, WbioVerify, Focus, &Question->User, WINBIO_SUBTYPE_ANY));
        if (FAILED(Status))
            return Status;
        Question->Waiting = TRUE;
    }
    WBIO_CALL(Status, WbioWait(Question->Session, Focus, 0, &Touch));
    if (Status == S_FALSE || FAILED(Status))
        return Status;
    Question->Waiting = FALSE;
    if (Touch.Status == WINBIO_E_NO_MATCH)
        *Text = IDS_CONSENT_UNKNOWN;
    else if (Touch.Status == WINBIO_E_BAD_CAPTURE)
        *Text = IDS_CONSENT_REJECTED;
    else
        return Touch.Status;
    return S_FALSE;
}

static
HRESULT
CALLBACK
QuestionCallback(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam,
    _In_ LONG_PTR Data)
{
    PQUESTION Question = (PQUESTION)Data;
    HRESULT Status;
    UINT Text;

    UNREFERENCED_PARAMETER(WParam);
    UNREFERENCED_PARAMETER(LParam);
    if (Message == TDN_CREATED)
        SetForegroundWindow(Window);
    if (Message != TDN_TIMER || Question->Status != WINBIO_E_CANCELED)
        return S_OK;
    Status = Look(Question, GetForegroundWindow() == Window ? WbioWindowFocus : WbioNoFocus, &Text);
    if (Text)
    {
        MakeContent(Question, Text);
        SendMessageW(Window, TDM_SET_ELEMENT_TEXT, TDE_CONTENT, (LPARAM)Question->Content);
    }
    if (Status != S_FALSE)
    {
        Question->Status = Status;
        SendMessageW(Window, TDM_CLICK_BUTTON, IDCANCEL, 0);
    }
    return S_OK;
}

static
HRESULT
ShowQuestion(
    _Inout_ PQUESTION Question,
    _In_opt_ HWND Owner)
{
    ACTCTXW Activation = { sizeof(Activation) };
    TASKDIALOGCONFIG Config = { sizeof(Config) };
    WCHAR Title[TEXT_LIMIT], Heading[TEXT_LIMIT];
    HRESULT Status = E_FAIL;
    ULONG_PTR Cookie;
    TASK_DIALOG Show;
    HMODULE Controls;
    HANDLE Context;

    LoadStringW(Question->Module, IDS_CONSENT_TITLE, Title, ARRAYSIZE(Title));
    LoadStringW(Question->Module, IDS_CONSENT_HEADING, Heading, ARRAYSIZE(Heading));
    MakeContent(Question, IDS_CONSENT_TOUCH);
    Config.hwndParent = Owner;
    Config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_CALLBACK_TIMER | (Owner ? TDF_POSITION_RELATIVE_TO_WINDOW : 0);
    Config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    Config.pszWindowTitle = Title;
    Config.pszMainIcon = TD_SHIELD_ICON;
    Config.pszMainInstruction = Heading;
    Config.pszContent = Question->Content;
    Config.pfCallback = QuestionCallback;
    Config.lpCallbackData = (LONG_PTR)Question;

    /* The program may know only the old controls */
    Activation.dwFlags = ACTCTX_FLAG_HMODULE_VALID | ACTCTX_FLAG_RESOURCE_NAME_VALID;
    Activation.hModule = Question->Module;
    Activation.lpResourceName = MAKEINTRESOURCEW(ISOLATIONAWARE_MANIFEST_RESOURCE_ID);
    Context = CreateActCtxW(&Activation);
    if (Context == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());
    if (ActivateActCtx(Context, &Cookie))
    {
        Controls = LoadLibraryW(L"comctl32.dll");
        Show = Controls ? (TASK_DIALOG)(PVOID)GetProcAddress(Controls, "TaskDialogIndirect") : NULL;
        if (Show)
            Status = Show(&Config, NULL, NULL, NULL);
        DeactivateActCtx(0, Cookie);
        if (Controls)
            FreeLibrary(Controls);
    }
    ReleaseActCtx(Context);
    return Status;
}

HRESULT
WbioAskConsent(
    _In_ HINSTANCE Module,
    _In_opt_ HWND Owner,
    _In_opt_ PCWSTR Message,
    _Out_ WBIO_SESSION *Session)
{
    QUESTION Question = { .Module = Module, .Message = Message, .Status = WINBIO_E_CANCELED };
    HRESULT Status;

    *Session = NULL;
    Status = Open(&Question.User, &Question.Session);
    if (FAILED(Status))
        return Status;
    Status = ShowQuestion(&Question, Owner);
    if (SUCCEEDED(Status))
        Status = Question.Status;
    if (FAILED(Status))
        WbioEndConsent(&Question.Session);
    *Session = Question.Session;
    return Status;
}
