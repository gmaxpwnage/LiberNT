/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests of programs, and who may make them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "wbiosrvc.h"
#include <sddl.h>

#define SESSION_LIMIT               64
#define POLICY_KEY                  L"SOFTWARE\\Policies\\Microsoft\\Biometrics"
#define SIGN_IN_POLICY_KEY          POLICY_KEY L"\\Credential Provider"
#define ACCOUNTS_KEY                L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WinBio\\AccountInfo"

typedef struct _CALLER
{
    WBIO_OWNER User;
    DWORD Session;
    BOOLEAN System;
    BOOLEAN Administrator;
} CALLER, *PCALLER;

static ULONG_PTR LastId;

static
BOOLEAN
IsMember(
    _In_ HANDLE Token,
    _In_ WELL_KNOWN_SID_TYPE Type)
{
    UCHAR Sid[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(Sid);
    BOOL Member = FALSE;

    return CreateWellKnownSid(Type, NULL, Sid, &Size) && CheckTokenMembership(Token, Sid, &Member) && Member;
}

static
HRESULT
GetCaller(
    _In_ handle_t Binding,
    _Out_ PCALLER Caller)
{
    union
    {
        TOKEN_USER User;
        UCHAR Bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } Buffer;
    HRESULT Status = E_ACCESSDENIED;
    HANDLE Token = NULL;
    DWORD Size;

    ZeroMemory(Caller, sizeof(*Caller));
    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return E_ACCESSDENIED;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        Token = NULL;
    RpcRevertToSelfEx(Binding);
    if (!Token)
        return E_ACCESSDENIED;
    if (GetTokenInformation(Token, TokenUser, &Buffer, sizeof(Buffer), &Size) &&
        GetTokenInformation(Token, TokenSessionId, &Caller->Session, sizeof(Caller->Session), &Size) &&
        GetLengthSid(Buffer.User.User.Sid) <= sizeof(Caller->User.Sid))
    {
        Caller->User.Size = GetLengthSid(Buffer.User.User.Sid);
        CopyMemory(Caller->User.Sid, Buffer.User.User.Sid, Caller->User.Size);
        Caller->System = IsWellKnownSid(Buffer.User.User.Sid, WinLocalSystemSid) != FALSE;
        Caller->Administrator = Caller->System || IsMember(Token, WinBuiltinAdministratorsSid);
        Status = S_OK;
    }
    CloseHandle(Token);
    return Status;
}

static
BOOLEAN
IsAllowed(
    _In_ PCWSTR Key)
{
    DWORD Value, Size = sizeof(Value);

    return RegGetValueW(HKEY_LOCAL_MACHINE, Key, L"Enabled", RRF_RT_REG_DWORD, NULL, &Value, &Size) != ERROR_SUCCESS || Value;
}

static
BOOLEAN
TakeOwner(
    _In_ const WBIO_SID *Sid,
    _Out_ PWBIO_OWNER Owner)
{
    ZeroMemory(Owner, sizeof(*Owner));
    if (Sid->Size < sizeof(SID) || Sid->Size > sizeof(Owner->Sid) || !IsValidSid((PSID)Sid->Data) || GetLengthSid((PSID)Sid->Data) != Sid->Size)
        return FALSE;
    Owner->Size = Sid->Size;
    CopyMemory(Owner->Sid, Sid->Data, Sid->Size);
    return TRUE;
}

static
VOID
GiveOwner(
    _In_ const WBIO_OWNER *Owner,
    _Out_ WBIO_SID *Sid)
{
    ZeroMemory(Sid, sizeof(*Sid));
    Sid->Size = Owner->Size;
    CopyMemory(Sid->Data, Owner->Sid, Owner->Size);
}

/* Programs only ever name a session by its number, so that a closed one cannot be used */
static
PCLIENT
FindClient(
    _In_ WBIO_SESSION Session)
{
    PCORE_SESSION Place;

    for (Place = Core.Sessions; Place; Place = Place->Next)
    {
        PCLIENT Client = CONTAINING_RECORD(Place, CLIENT, Core);

        if (Client->Id == (ULONG_PTR)Session && !Client->Closing)
            return Client;
    }
    return NULL;
}

static
PWBIO_RECORD
FindAnyone(
    _In_ UCHAR Finger)
{
    ULONG Index;

    for (Index = 0; Index < Core.Store.Count; ++Index)
    {
        if (Finger == WINBIO_SUBTYPE_ANY || Core.Store.Records[Index].Finger == Finger)
            return &Core.Store.Records[Index];
    }
    return NULL;
}

/* Lets programs see without the service whether an account has a finger */
static
VOID
PublishAccounts(VOID)
{
    const DWORD Fingerprint = WINBIO_TYPE_FINGERPRINT;
    DWORD Index;
    PWSTR Name;
    HKEY Key;

    RegDeleteTreeW(HKEY_LOCAL_MACHINE, ACCOUNTS_KEY);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, ACCOUNTS_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL))
        return;
    for (Index = 0; Index < Core.Store.Count; ++Index)
    {
        if (!ConvertSidToStringSidW(Core.Store.Records[Index].Owner.Sid, &Name))
            continue;
        RegSetKeyValueW(Key, Name, L"EnrolledFactors", REG_DWORD, &Fingerprint, sizeof(Fingerprint));
        LocalFree(Name);
    }
    RegCloseKey(Key);
}

LONG
WbioOpenSession(
    handle_t Binding,
    WBIO_SESSION *Session)
{
    PCORE_SESSION Place;
    ULONG Count = 0;
    PCLIENT Client;
    HRESULT Status;
    CALLER Caller;

    *Session = NULL;
    Status = GetCaller(Binding, &Caller);
    if (FAILED(Status))
        return Status;
    if (!IsAllowed(POLICY_KEY))
        return WINBIO_E_DISABLED;
    Client = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Client));
    if (!Client)
        return E_OUTOFMEMORY;
    Client->Core.Owner = Caller.User;
    Client->Core.Administrator = Caller.Administrator;
    Client->System = Caller.System;
    Client->Session = Caller.Session;
    EngineLock(FALSE);
    for (Place = Core.Sessions; Place; Place = Place->Next)
        ++Count;
    if (Count < SESSION_LIMIT || Caller.System)
    {
        Client->Id = ++LastId;
        CoreAddSession(&Core, &Client->Core);
        *Session = (WBIO_SESSION)Client->Id;
    }
    EngineUnlock(FALSE);
    if (*Session)
        return S_OK;
    HeapFree(GetProcessHeap(), 0, Client);
    return HRESULT_FROM_WIN32(ERROR_TOO_MANY_SESS);
}

static
VOID
EndSession(
    _In_ WBIO_SESSION Session)
{
    PCLIENT Client;

    EngineLock(TRUE);
    Client = FindClient(Session);
    if (Client)
    {
        Client->Closing = TRUE;
        CoreCancel(&Client->Core);
        EngineWake();
        while (Client->Waiters)
            EngineSleep(INFINITE);
        CoreRemoveSession(&Core, &Client->Core);
        HeapFree(GetProcessHeap(), 0, Client);
    }
    EngineUnlock(TRUE);
}

LONG
WbioCloseSession(
    WBIO_SESSION *Session)
{
    EndSession(*Session);
    *Session = NULL;
    return S_OK;
}

VOID
__RPC_USER
WBIO_SESSION_rundown(
    WBIO_SESSION Session)
{
    EndSession(Session);
}

LONG
WbioGetSensor(
    handle_t Binding,
    WBIO_SENSOR *Sensor)
{
    UNREFERENCED_PARAMETER(Binding);
    if (!IsAllowed(POLICY_KEY))
    {
        ZeroMemory(Sensor, sizeof(*Sensor));
        return WINBIO_E_DISABLED;
    }
    return EngineGetSensor(Sensor);
}

static
HRESULT
SetFocusOf(
    _Inout_ PCLIENT Client,
    _In_ DWORD Focus)
{
    C_ASSERT(WbioWindowFocus == (DWORD)CoreWindowFocus && WbioManualFocus == (DWORD)CoreManualFocus);
    C_ASSERT(WbioIdentify == (DWORD)CoreIdentify && WbioEnrollCapture == (DWORD)CoreEnroll);
    if (Focus > WbioManualFocus)
        return E_INVALIDARG;
    if (!Client->System)
    {
        if (Focus == WbioManualFocus)
            return E_ACCESSDENIED;
        if (Client->Session != WTSGetActiveConsoleSessionId())
            Focus = WbioNoFocus;
    }
    Client->Core.Focus = (CORE_FOCUS)Focus;
    return S_OK;
}

LONG
WbioStart(
    WBIO_SESSION Session,
    DWORD Operation,
    DWORD Focus,
    WBIO_SID *Claim,
    BYTE Finger)
{
    BOOLEAN Quiet = Focus == WbioManualFocus;
    WBIO_OWNER Owner;
    PCLIENT Client;
    HRESULT Status;

    if (Operation < WbioIdentify || Operation > WbioEnrollCapture || (!TakeOwner(Claim, &Owner) && Claim->Size))
        return E_INVALIDARG;
    if (Quiet && Operation == WbioIdentify && !IsAllowed(SIGN_IN_POLICY_KEY))
        return WINBIO_E_CRED_PROV_DISABLED;
    EngineLock(Quiet);
    Client = FindClient(Session);
    if (!Client)
        Status = E_HANDLE;
    else if (!Client->System && Client->Session != WTSGetActiveConsoleSessionId())
        Status = WINBIO_E_NOT_ACTIVE_CONSOLE;
    else
        Status = SetFocusOf(Client, Focus);
    if (SUCCEEDED(Status))
        Status = CoreStart(&Core, &Client->Core, (CORE_OPERATION)Operation, Owner.Size ? &Owner : NULL, Finger);
    EngineUnlock(Quiet);
    return Status;
}

LONG
WbioWait(
    WBIO_SESSION Session,
    DWORD Focus,
    DWORD Milliseconds,
    WBIO_TOUCH *Touch)
{
    ULONGLONG Now = GetTickCount64(), End = Now + Milliseconds;
    PCLIENT Client;
    HRESULT Status;

    ZeroMemory(Touch, sizeof(*Touch));
    EngineLock(FALSE);
    Client = FindClient(Session);
    if (!Client)
        Status = E_HANDLE;
    else if (Client->Core.Operation == CoreNothing || Client->Waiters)
        Status = WINBIO_E_INVALID_OPERATION;
    else
        Status = SetFocusOf(Client, Focus);
    if (SUCCEEDED(Status))
    {
        ++Client->Waiters;
        while (!Client->Core.Done && !Client->Closing && (Now = GetTickCount64()) < End)
            EngineSleep((DWORD)(End - Now));
        --Client->Waiters;
        Status = S_FALSE;
        if (Client->Core.Done)
        {
            const CORE_RESULT *Result = &Client->Core.Result;

            Touch->Status = Result->Status;
            GiveOwner(&Result->Owner, &Touch->Owner);
            Touch->Finger = Result->Finger;
            Touch->Match = Result->Match;
            Touch->Reject = Result->Reject;
            Touch->Percent = Client->Core.Operation == CoreEnroll ? Core.EnrollPercent : 0;
            Client->Core.Operation = CoreNothing;
            Client->Core.Done = FALSE;
            Status = S_OK;
        }
    }
    EngineUnlock(FALSE);
    return Status;
}

LONG
WbioCancel(
    WBIO_SESSION Session)
{
    PCLIENT Client;

    EngineLock(FALSE);
    Client = FindClient(Session);
    if (Client)
        CoreCancel(&Client->Core);
    EngineUnlock(FALSE);
    return Client ? S_OK : E_HANDLE;
}

LONG
WbioLock(
    WBIO_SESSION Session)
{
    PCLIENT Client;
    HRESULT Status;

    EngineLock(FALSE);
    Client = FindClient(Session);
    Status = Client ? CoreLock(&Core, &Client->Core) : E_HANDLE;
    EngineUnlock(FALSE);
    return Status;
}

LONG
WbioUnlock(
    WBIO_SESSION Session)
{
    PCLIENT Client;

    EngineLock(FALSE);
    Client = FindClient(Session);
    if (Client)
        CoreUnlock(&Core, &Client->Core);
    EngineUnlock(FALSE);
    return Client ? S_OK : E_HANDLE;
}

LONG
WbioEnrollBegin(
    WBIO_SESSION Session,
    BYTE Finger)
{
    PCLIENT Client;
    HRESULT Status;

    EngineLock(TRUE);
    Client = FindClient(Session);
    Status = Client ? CoreEnrollBegin(&Core, &Client->Core, Finger) : E_HANDLE;
    EngineUnlock(TRUE);
    return Status;
}

LONG
WbioEnrollCommit(
    WBIO_SESSION Session,
    WBIO_SID *Owner,
    BYTE *New)
{
    BOOLEAN IsNew = FALSE;
    PCLIENT Client;
    HRESULT Status;

    ZeroMemory(Owner, sizeof(*Owner));
    EngineLock(TRUE);
    Client = FindClient(Session);
    Status = Client ? CoreEnrollCommit(&Core, &Client->Core, &IsNew) : E_HANDLE;
    if (SUCCEEDED(Status))
    {
        GiveOwner(&Client->Core.Owner, Owner);
        PublishAccounts();
    }
    EngineUnlock(TRUE);
    *New = IsNew;
    return Status;
}

LONG
WbioEnrollDiscard(
    WBIO_SESSION Session)
{
    PCLIENT Client;
    HRESULT Status;

    EngineLock(TRUE);
    Client = FindClient(Session);
    Status = Client ? CoreEnrollDiscard(&Core, &Client->Core) : E_HANDLE;
    EngineUnlock(TRUE);
    return Status;
}

LONG
WbioEnumerate(
    WBIO_SESSION Session,
    WBIO_SID *Owner,
    BYTE Fingers[16],
    DWORD *Count)
{
    WBIO_OWNER Account;
    PCLIENT Client;
    HRESULT Status;
    ULONG Number = 0;

    C_ASSERT(WBIO_MAX_FINGERS == STORE_LIMIT);
    ZeroMemory(Fingers, WBIO_MAX_FINGERS);
    *Count = 0;
    if (!TakeOwner(Owner, &Account))
        return E_INVALIDARG;
    EngineLock(FALSE);
    Client = FindClient(Session);
    Status = Client ? CoreEnumerate(&Core, &Client->Core, &Account, Fingers, &Number) : E_HANDLE;
    EngineUnlock(FALSE);
    *Count = Number;
    return Status;
}

LONG
WbioDelete(
    WBIO_SESSION Session,
    WBIO_SID *Owner,
    BYTE Finger)
{
    WBIO_OWNER Account;
    PWBIO_RECORD Record;
    BOOLEAN Everyone;
    PCLIENT Client;
    HRESULT Status;

    Everyone = !Owner->Size;
    if (!TakeOwner(Owner, &Account) && !Everyone)
        return E_INVALIDARG;
    EngineLock(TRUE);
    Client = FindClient(Session);
    if (!Client)
        Status = E_HANDLE;
    else if (!Everyone)
        Status = CoreDelete(&Core, &Client->Core, &Account, Finger);
    else if (!Client->Core.Administrator)
        Status = E_ACCESSDENIED;
    else
    {
        Status = WINBIO_E_DATABASE_NO_SUCH_RECORD;
        while ((Record = FindAnyone(Finger)) != NULL)
        {
            Account = Record->Owner;
            Status = CoreDelete(&Core, &Client->Core, &Account, Finger);
            if (FAILED(Status))
                break;
        }
    }
    if (SUCCEEDED(Status))
        PublishAccounts();
    EngineUnlock(TRUE);
    return Status;
}

LONG
WbioSetCredential(
    handle_t Binding,
    WCHAR *Password)
{
    WCHAR Name[256], Domain[256];
    DWORD NameLength = ARRAYSIZE(Name), DomainLength = ARRAYSIZE(Domain);
    SID_NAME_USE Use;
    HRESULT Status;
    CALLER Caller;
    HANDLE Token;

    Status = GetCaller(Binding, &Caller);
    if (SUCCEEDED(Status) && !IsAllowed(SIGN_IN_POLICY_KEY))
        Status = WINBIO_E_CRED_PROV_DISABLED;
    if (SUCCEEDED(Status))
    {
        EngineLock(FALSE);
        if (!StoreFindFinger(&Core.Store, &Caller.User, WINBIO_SUBTYPE_ANY))
            Status = WINBIO_E_UNKNOWN_ID;
        EngineUnlock(FALSE);
    }
    if (SUCCEEDED(Status) && !LookupAccountSidW(NULL, Caller.User.Sid, Name, &NameLength, Domain, &DomainLength, &Use))
        Status = HRESULT_FROM_WIN32(GetLastError());
    if (SUCCEEDED(Status))
    {
        if (LogonUserW(Name, Domain, Password, LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, &Token))
            CloseHandle(Token);
        else
            Status = GetLastError() == ERROR_LOGON_FAILURE ? SEC_E_LOGON_DENIED : HRESULT_FROM_WIN32(GetLastError());
    }
    SecureZeroMemory(Password, wcslen(Password) * sizeof(WCHAR));
    if (FAILED(Status))
        return Status;
    EngineLock(FALSE);
    Status = CoreSetTrust(&Core, &Caller.User, TRUE);
    EngineUnlock(FALSE);
    return Status;
}

LONG
WbioRemoveCredential(
    handle_t Binding,
    WBIO_SID *Owner)
{
    WBIO_OWNER Account;
    HRESULT Status;
    CALLER Caller;

    if (!TakeOwner(Owner, &Account) && Owner->Size)
        return E_INVALIDARG;
    Status = GetCaller(Binding, &Caller);
    if (FAILED(Status))
        return Status;
    if (!Caller.Administrator && !StoreSameOwner(&Account, &Caller.User))
        return E_ACCESSDENIED;
    EngineLock(FALSE);
    if (Account.Size && !CoreIsTrusted(&Core, &Account))
        Status = WINBIO_E_CRED_PROV_NO_CREDENTIAL;
    else
        Status = CoreSetTrust(&Core, Account.Size ? &Account : NULL, FALSE);
    EngineUnlock(FALSE);
    return Status;
}

LONG
WbioGetCredential(
    handle_t Binding,
    WBIO_SID *Owner,
    BYTE *Set)
{
    WBIO_OWNER Account;
    HRESULT Status;
    CALLER Caller;

    *Set = FALSE;
    if (!TakeOwner(Owner, &Account))
        return E_INVALIDARG;
    Status = GetCaller(Binding, &Caller);
    if (FAILED(Status))
        return Status;
    if (!Caller.Administrator && !StoreSameOwner(&Account, &Caller.User))
        return E_ACCESSDENIED;
    EngineLock(FALSE);
    *Set = CoreIsTrusted(&Core, &Account);
    EngineUnlock(FALSE);
    return S_OK;
}

LONG
WbioPasswordAccepted(
    handle_t Binding)
{
    HRESULT Status;
    CALLER Caller;

    Status = GetCaller(Binding, &Caller);
    if (FAILED(Status))
        return Status;
    if (!Caller.System)
        return E_ACCESSDENIED;
    EngineLock(FALSE);
    Core.Failures = 0;
    EngineUnlock(FALSE);
    return S_OK;
}

static
HRESULT
TakeProof(
    _In_ WBIO_SESSION Session,
    _Out_ PWBIO_OWNER Owner)
{
    HRESULT Status = E_HANDLE;
    PCLIENT Client;

    ZeroMemory(Owner, sizeof(*Owner));
    EngineLock(FALSE);
    Client = FindClient(Session);
    if (Client)
    {
        *Owner = Client->Core.Owner;
        Status = CoreTakeProof(&Client->Core, GetTickCount64()) ? S_OK : S_FALSE;
    }
    EngineUnlock(FALSE);
    return Status;
}

LONG
WbioTakeProof(
    WBIO_SESSION Session)
{
    WBIO_OWNER Owner;

    return TakeProof(Session, &Owner);
}

LONG
WbioCreateKey(
    WBIO_SESSION Session,
    WCHAR *Name,
    BYTE Replace,
    BYTE Modulus[256],
    BYTE Exponent[3])
{
    WBIO_OWNER Owner;
    HRESULT Status;

    ZeroMemory(Modulus, WBIO_KEY_SIZE);
    ZeroMemory(Exponent, WBIO_EXPONENT_SIZE);
    Status = TakeProof(Session, &Owner);
    if (Status == S_FALSE)
        return E_ACCESSDENIED;
    return FAILED(Status) ? Status : KeyCreate(&Owner, Name, Replace != 0, Modulus, Exponent);
}

LONG
WbioOpenKey(
    handle_t Binding,
    WCHAR *Name,
    BYTE Modulus[256],
    BYTE Exponent[3])
{
    HRESULT Status;
    CALLER Caller;

    ZeroMemory(Modulus, WBIO_KEY_SIZE);
    ZeroMemory(Exponent, WBIO_EXPONENT_SIZE);
    Status = GetCaller(Binding, &Caller);
    return FAILED(Status) ? Status : KeyOpen(&Caller.User, Name, Modulus, Exponent);
}

LONG
WbioSign(
    WBIO_SESSION Session,
    WCHAR *Name,
    BYTE Digest[32],
    BYTE Signature[256])
{
    WBIO_OWNER Owner;
    HRESULT Status;

    ZeroMemory(Signature, WBIO_KEY_SIZE);
    Status = TakeProof(Session, &Owner);
    if (Status == S_FALSE)
        return E_ACCESSDENIED;
    return FAILED(Status) ? Status : KeySign(&Owner, Name, Digest, Signature);
}

LONG
WbioDeleteKey(
    handle_t Binding,
    WCHAR *Name)
{
    HRESULT Status;
    CALLER Caller;

    Status = GetCaller(Binding, &Caller);
    return FAILED(Status) ? Status : KeyDelete(&Caller.User, Name);
}

PVOID
__RPC_USER
MIDL_user_allocate(
    SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
__RPC_USER
MIDL_user_free(
    PVOID Memory)
{
    HeapFree(GetProcessHeap(), 0, Memory);
}

RPC_STATUS
ServerStart(VOID)
{
    RPC_STATUS Error;

    EngineLock(FALSE);
    PublishAccounts();
    EngineUnlock(FALSE);
    Error = RpcServerUseProtseqEpW(L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, WBIO_ENDPOINT, NULL);
    if (Error != RPC_S_OK && Error != RPC_S_DUPLICATE_ENDPOINT)
        return Error;
    Error = RpcServerRegisterIf(wbiosrvc_v1_0_s_ifspec, NULL, NULL);
    if (Error != RPC_S_OK)
        return Error;
    Error = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    return Error == RPC_S_ALREADY_LISTENING ? RPC_S_OK : Error;
}

VOID
ServerStop(VOID)
{
    RpcServerUnregisterIf(wbiosrvc_v1_0_s_ifspec, NULL, TRUE);
}
