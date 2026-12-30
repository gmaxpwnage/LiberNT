/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which program a touch belongs to and what it means
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include "core.h"

#define SENSOR_LIST_LIMIT           32

static
VOID
Finish(
    _Inout_ PCORE_SESSION Session,
    _In_ HRESULT Status)
{
    Session->Result.Status = Status;
    Session->Done = TRUE;
}

static
VOID
DropEnroll(
    _Inout_ PWBIO_CORE Core)
{
    PCORE_SESSION Session = Core->Enroller;

    if (!Session)
        return;
    if (Core->EnrollStarted)
        (VOID)Core->Device->Discard(Core->Context);
    Core->Enroller = NULL;
    Core->EnrollStarted = Core->EnrollReady = FALSE;
    if (Session->Operation == CoreEnroll && !Session->Done)
        Finish(Session, WINBIO_E_CANCELED);
}

VOID
CoreAddSession(
    _Inout_ PWBIO_CORE Core,
    _Inout_ PCORE_SESSION Session)
{
    Session->Next = Core->Sessions;
    Core->Sessions = Session;
}

VOID
CoreRemoveSession(
    _Inout_ PWBIO_CORE Core,
    _Inout_ PCORE_SESSION Session)
{
    PCORE_SESSION *Place;

    if (Core->Enroller == Session)
        DropEnroll(Core);
    CoreUnlock(Core, Session);
    for (Place = &Core->Sessions; *Place; Place = &(*Place)->Next)
    {
        if (*Place == Session)
        {
            *Place = Session->Next;
            break;
        }
    }
    Session->Next = NULL;
}

/* Tries that could open something are counted, others are not */
static
BOOLEAN
IsGuarded(
    _In_ const CORE_SESSION *Session)
{
    return (Session->Operation == CoreIdentify && Session->Focus == CoreManualFocus) ||
           (Session->Operation == CoreVerify && StoreSameOwner(&Session->Claim, &Session->Owner));
}

HRESULT
CoreStart(
    _Inout_ PWBIO_CORE Core,
    _Inout_ PCORE_SESSION Session,
    _In_ CORE_OPERATION Operation,
    _In_opt_ const WBIO_OWNER *Claim,
    _In_ UCHAR Finger)
{
    if (Session->Operation != CoreNothing)
        return WINBIO_E_SESSION_BUSY;
    if (Operation == CoreVerify && (!Claim || !Claim->Size || Finger == WINBIO_SUBTYPE_NO_INFORMATION))
        return E_INVALIDARG;
    if (Operation == CoreEnroll)
    {
        if (Core->Enroller != Session || Core->EnrollReady)
            return WINBIO_E_INVALID_OPERATION;
    }
    else if (Core->Enroller)
    {
        if (Session->Focus != CoreManualFocus)
            return WINBIO_E_ENROLLMENT_IN_PROGRESS;
        DropEnroll(Core);
    }
    ZeroMemory(&Session->Result, sizeof(Session->Result));
    ZeroMemory(&Session->Claim, sizeof(Session->Claim));
    if (Claim)
        Session->Claim = *Claim;
    Session->Finger = Finger;
    Session->Operation = Operation;
    Session->Done = Session->Proven = FALSE;
    Session->Order = ++Core->Order;
    if (IsGuarded(Session) && Core->Failures >= CORE_FAILURE_LIMIT)
    {
        Session->Operation = CoreNothing;
        return WINBIO_E_CRED_PROV_SECURITY_LOCKOUT;
    }
    return S_OK;
}

VOID
CoreCancel(
    _Inout_ PCORE_SESSION Session)
{
    if (Session->Operation != CoreNothing && !Session->Done)
        Finish(Session, WINBIO_E_CANCELED);
}

PCORE_SESSION
CoreNext(
    _In_ PWBIO_CORE Core)
{
    PCORE_SESSION Session, Best = NULL;
    CORE_FOCUS Focus = CoreWindowFocus;

    for (Session = Core->Sessions; Session; Session = Session->Next)
    {
        if (Session->Focus == CoreManualFocus)
            Focus = CoreManualFocus;
    }
    for (Session = Core->Sessions; Session; Session = Session->Next)
    {
        if (Focus != CoreManualFocus && Core->Locker && Core->Locker != Session)
            continue;
        if (Session->Focus == Focus && Session->Operation != CoreNothing && !Session->Done && (!Best || Session->Order > Best->Order))
            Best = Session;
    }
    return Best;
}

UCHAR
CorePrepare(
    _Inout_ PWBIO_CORE Core,
    _Inout_ PCORE_SESSION Session)
{
    HRESULT Status;

    if (Session->Operation != CoreEnroll || !Core->EnrollChecked)
        return WINBIO_PURPOSE_IDENTIFY;
    if (!Core->EnrollStarted)
    {
        Status = Core->Device->Begin(Core->Context);
        if (FAILED(Status))
        {
            Finish(Session, Status);
            return 0;
        }
        Core->EnrollStarted = TRUE;
    }
    return WINBIO_PURPOSE_ENROLL;
}

/* The first touch only makes sure that the finger does not belong to anybody yet */
static
VOID
TouchEnroll(
    _Inout_ PWBIO_CORE Core,
    _Inout_ PCORE_SESSION Session,
    _In_ const CORE_SAMPLE *Sample)
{
    PWBIO_RECORD Record;

    if (!Core->EnrollChecked)
    {
        Record = StoreFindTemplate(&Core->Store, Sample->Template);
        if (Record && (!StoreSameOwner(&Record->Owner, &Session->Owner) || Record->Finger != Core->EnrollFinger))
        {
            Finish(Session, WINBIO_E_DUPLICATE_TEMPLATE);
            DropEnroll(Core);
            return;
        }
        Core->EnrollChecked = TRUE;
        Finish(Session, WINBIO_I_MORE_DATA);
        return;
    }
    if (Sample->Remaining >= Core->EnrollTotal)
        Core->EnrollTotal = Sample->Remaining + 1;
    Core->EnrollPercent = (Core->EnrollTotal - Sample->Remaining) * 100 / Core->EnrollTotal;
    Core->EnrollReady = Sample->Remaining == 0;
    Finish(Session, Core->EnrollReady ? S_OK : WINBIO_I_MORE_DATA);
}

VOID
CoreTouch(
    _Inout_ PWBIO_CORE Core,
    _Inout_ PCORE_SESSION Session,
    _In_ const CORE_SAMPLE *Sample,
    _In_ ULONGLONG Now)
{
    PCORE_RESULT Result = &Session->Result;
    PWBIO_RECORD Record;
    BOOLEAN Guarded = IsGuarded(Session);

    if (FAILED(Sample->Error))
    {
        Finish(Session, Sample->Error);
        return;
    }
    if (Sample->Reject)
    {
        Result->Reject = Sample->Reject;
        Finish(Session, WINBIO_E_BAD_CAPTURE);
        return;
    }
    if (Session->Operation == CoreEnroll)
    {
        TouchEnroll(Core, Session, Sample);
        return;
    }
    if (Session->Operation == CoreLocate)
    {
        Finish(Session, S_OK);
        return;
    }
    Record = StoreFindTemplate(&Core->Store, Sample->Template);
    if (Session->Operation == CoreVerify)
    {
        Result->Match = Record && StoreSameOwner(&Record->Owner, &Session->Claim) &&
                        (Session->Finger == WINBIO_SUBTYPE_ANY || Session->Finger == Record->Finger);
        Finish(Session, Result->Match ? S_OK : WINBIO_E_NO_MATCH);
        if (!Result->Match)
            Record = NULL;
    }
    else
        Finish(Session, Record ? S_OK : WINBIO_E_UNKNOWN_ID);
    if (Record)
    {
        Result->Owner = Record->Owner;
        Result->Finger = Record->Finger;
    }
    if (!Guarded)
        return;
    if (!Record)
    {
        if (++Core->Failures >= CORE_FAILURE_LIMIT)
            Result->Status = WINBIO_E_CRED_PROV_SECURITY_LOCKOUT;
    }
    else if (!Record->Trusted)
    {
        if (Session->Operation == CoreIdentify)
            Result->Status = WINBIO_E_CRED_PROV_NO_CREDENTIAL;
    }
    else
    {
        Core->Failures = 0;
        Session->Proven = StoreSameOwner(&Record->Owner, &Session->Owner);
        Session->ProofTime = Now;
    }
}

HRESULT
CoreLock(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session)
{
    if (Core->Enroller)
        return WINBIO_E_ENROLLMENT_IN_PROGRESS;
    if (Core->Locker == Session)
        return WINBIO_E_LOCK_VIOLATION;
    if (Core->Locker)
        return S_FALSE;
    Core->Locker = Session;
    return S_OK;
}

VOID
CoreUnlock(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session)
{
    if (Core->Locker == Session)
        Core->Locker = NULL;
}

static
BOOLEAN
IsFinger(
    _In_ UCHAR Finger)
{
    return (Finger >= WINBIO_ANSI_381_POS_RH_THUMB && Finger <= WINBIO_ANSI_381_POS_LH_LITTLE_FINGER) ||
           (Finger >= WINBIO_ANSI_381_POS_RH_FOUR_FINGERS && Finger <= WINBIO_ANSI_381_POS_TWO_THUMBS) ||
           (Finger >= WINBIO_FINGER_UNSPECIFIED_POS_01 && Finger <= WINBIO_FINGER_UNSPECIFIED_POS_10);
}

/* The sensor may give the number of a finger it lost to the next one, which then must not open the old account */
static
HRESULT
ForgetLost(
    _Inout_ PWBIO_CORE Core,
    _In_reads_(Count) const ULONG *Templates,
    _In_ ULONG Count)
{
    WBIO_STORE Before = Core->Store;
    ULONG Record = 0, Index;

    while (Record < Core->Store.Count)
    {
        for (Index = 0; Index < Count && Templates[Index] != Core->Store.Records[Record].Template; ++Index);
        if (Index < Count)
            ++Record;
        else
            StoreRemove(&Core->Store, &Core->Store.Records[Record]);
    }
    if (Core->Store.Count == Before.Count || SUCCEEDED(Core->Device->Save(Core->Context, &Core->Store)))
        return S_OK;
    Core->Store = Before;
    return WINBIO_E_DATABASE_WRITE_ERROR;
}

/* Fingers that no account owns, left behind by a lost file or a crash, take up room and open nothing */
static
HRESULT
CountRoom(
    _Inout_ PWBIO_CORE Core,
    _Out_ PULONG Used,
    _Out_ PULONG Room)
{
    ULONG Templates[SENSOR_LIST_LIMIT], Count = 0, Index;
    HRESULT Status;

    *Used = *Room = 0;
    Status = Core->Device->List(Core->Context, Templates, SENSOR_LIST_LIMIT, &Count, Room);
    if (SUCCEEDED(Status))
        Status = ForgetLost(Core, Templates, Count);
    if (FAILED(Status))
        return Status;
    for (Index = 0; Index < Count; ++Index)
    {
        if (StoreFindTemplate(&Core->Store, Templates[Index]) || FAILED(Core->Device->Delete(Core->Context, Templates[Index])))
            ++*Used;
    }
    return S_OK;
}

HRESULT
CoreEnrollBegin(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session,
    _In_ UCHAR Finger)
{
    ULONG Used, Room;
    HRESULT Status;

    if (!IsFinger(Finger))
        return E_INVALIDARG;
    if (Core->Enroller)
        return WINBIO_E_ENROLLMENT_IN_PROGRESS;
    if (Core->Locker && Core->Locker != Session)
        return WINBIO_E_LOCK_VIOLATION;
    if (Session->Operation != CoreNothing)
        return WINBIO_E_SESSION_BUSY;
    Status = CountRoom(Core, &Used, &Room);
    if (FAILED(Status))
        return Status;
    if (Used >= Room || Core->Store.Count >= STORE_LIMIT)
        return WINBIO_E_DATABASE_FULL;
    Core->Enroller = Session;
    Core->EnrollFinger = Finger;
    Core->EnrollChecked = !Used;
    Core->EnrollStarted = Core->EnrollReady = FALSE;
    Core->EnrollTotal = Core->EnrollPercent = 0;
    return S_OK;
}

HRESULT
CoreEnrollCommit(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session,
    _Out_ PBOOLEAN New)
{
    WBIO_STORE Before = Core->Store;
    PWBIO_RECORD Record;
    ULONG Template = 0, Old = 0;
    HRESULT Status;

    *New = FALSE;
    if (Core->Enroller != Session || !Core->EnrollReady)
        return WINBIO_E_INVALID_OPERATION;
    Status = Core->Device->Commit(Core->Context, &Template);
    Core->Enroller = NULL;
    Core->EnrollStarted = Core->EnrollReady = FALSE;
    if (FAILED(Status))
        return Status;
    Record = StoreFindFinger(&Core->Store, &Session->Owner, Core->EnrollFinger);
    if (Record)
    {
        Old = Record->Template;
        StoreRemove(&Core->Store, Record);
    }
    Record = &Core->Store.Records[Core->Store.Count++];
    Record->Template = Template;
    Record->Finger = Core->EnrollFinger;
    Record->Trusted = FALSE;
    Record->Owner = Session->Owner;
    Status = Core->Device->Save(Core->Context, &Core->Store);
    if (FAILED(Status))
    {
        Core->Store = Before;
        (VOID)Core->Device->Delete(Core->Context, Template);
        return WINBIO_E_DATABASE_WRITE_ERROR;
    }
    if (Old)
        (VOID)Core->Device->Delete(Core->Context, Old);
    *New = !Old;
    return S_OK;
}

HRESULT
CoreEnrollDiscard(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session)
{
    if (Core->Enroller != Session)
        return WINBIO_E_INVALID_OPERATION;
    DropEnroll(Core);
    return S_OK;
}

static
BOOLEAN
MayManage(
    _In_ const CORE_SESSION *Session,
    _In_ const WBIO_OWNER *Owner)
{
    return Session->Administrator || StoreSameOwner(&Session->Owner, Owner);
}

HRESULT
CoreEnumerate(
    _In_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session,
    _In_ const WBIO_OWNER *Owner,
    _Out_writes_(STORE_LIMIT) PUCHAR Fingers,
    _Out_ PULONG Count)
{
    ULONG Index;

    *Count = 0;
    if (!MayManage(Session, Owner))
        return E_ACCESSDENIED;
    if (Core->Enroller)
        return WINBIO_E_ENROLLMENT_IN_PROGRESS;
    for (Index = 0; Index < Core->Store.Count; ++Index)
    {
        if (StoreSameOwner(&Core->Store.Records[Index].Owner, Owner))
            Fingers[(*Count)++] = Core->Store.Records[Index].Finger;
    }
    return *Count ? S_OK : WINBIO_E_UNKNOWN_ID;
}

HRESULT
CoreDelete(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger)
{
    WBIO_STORE Before = Core->Store;
    PWBIO_RECORD Record;
    ULONG Index;

    if (Finger == WINBIO_SUBTYPE_NO_INFORMATION)
        return E_INVALIDARG;
    if (!MayManage(Session, Owner))
        return E_ACCESSDENIED;
    if (Core->Enroller)
        return WINBIO_E_ENROLLMENT_IN_PROGRESS;
    if (!StoreFindFinger(&Core->Store, Owner, WINBIO_SUBTYPE_ANY))
        return WINBIO_E_UNKNOWN_ID;
    while ((Record = StoreFindFinger(&Core->Store, Owner, Finger)) != NULL)
        StoreRemove(&Core->Store, Record);
    if (Core->Store.Count == Before.Count)
        return WINBIO_E_DATABASE_NO_SUCH_RECORD;
    if (FAILED(Core->Device->Save(Core->Context, &Core->Store)))
    {
        Core->Store = Before;
        return WINBIO_E_DATABASE_WRITE_ERROR;
    }
    for (Index = 0; Index < Before.Count; ++Index)
    {
        if (!StoreFindTemplate(&Core->Store, Before.Records[Index].Template))
            (VOID)Core->Device->Delete(Core->Context, Before.Records[Index].Template);
    }
    return S_OK;
}

HRESULT
CoreSetTrust(
    _Inout_ PWBIO_CORE Core,
    _In_opt_ const WBIO_OWNER *Owner,
    _In_ BOOLEAN Trusted)
{
    WBIO_STORE Before = Core->Store;
    BOOLEAN Found = !Owner;
    ULONG Index;

    for (Index = 0; Index < Core->Store.Count; ++Index)
    {
        if (Owner && !StoreSameOwner(&Core->Store.Records[Index].Owner, Owner))
            continue;
        Core->Store.Records[Index].Trusted = Trusted;
        Found = TRUE;
    }
    if (!Found)
        return WINBIO_E_UNKNOWN_ID;
    if (FAILED(Core->Device->Save(Core->Context, &Core->Store)))
    {
        Core->Store = Before;
        return WINBIO_E_DATABASE_WRITE_ERROR;
    }
    return S_OK;
}

BOOLEAN
CoreIsTrusted(
    _In_ PWBIO_CORE Core,
    _In_ const WBIO_OWNER *Owner)
{
    ULONG Index;

    for (Index = 0; Index < Core->Store.Count; ++Index)
    {
        if (Core->Store.Records[Index].Trusted && StoreSameOwner(&Core->Store.Records[Index].Owner, Owner))
            return TRUE;
    }
    return FALSE;
}

BOOLEAN
CoreTakeProof(
    _Inout_ PCORE_SESSION Session,
    _In_ ULONGLONG Now)
{
    BOOLEAN Proven = Session->Proven && Now - Session->ProofTime <= CORE_PROOF_MILLISECONDS;

    Session->Proven = FALSE;
    return Proven;
}
