/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which program a touch belongs to and what it means
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include "core.h"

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
    (VOID)Core->Device->Discard(Core->Context);
    Core->Enroller = NULL;
    Core->EnrollReady = FALSE;
    if (Session->Operation == CoreEnroll && !Session->Done)
        Finish(Session, WINBIO_E_CANCELED);
}

static
HRESULT
Refresh(
    _Inout_ PWBIO_CORE Core,
    _In_ PWBIO_STORE Trusted)
{
    static WBIO_STORE Now;
    HRESULT Status;

    Status = Core->Device->List(Core->Context, &Now);
    if (FAILED(Status))
        return Status;
    StoreTakeTrust(&Now, Trusted);
    Core->Store = Now;
    return S_OK;
}

HRESULT
CoreLoad(
    _Inout_ PWBIO_CORE Core,
    _In_ PWBIO_STORE Trusted)
{
    return Refresh(Core, Trusted);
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
        if (Focus != CoreManualFocus && ((Core->Locker && Core->Locker != Session) || (Core->Enroller && Core->Enroller != Session)))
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
    if (Session->Operation == CoreEnroll)
        return WINBIO_PURPOSE_ENROLL;
    DropEnroll(Core);
    return Session->Operation == CoreVerify ? WINBIO_PURPOSE_VERIFY : WINBIO_PURPOSE_IDENTIFY;
}

/* An engine that knows a match only by the account leaves the finger open */
static
PWBIO_RECORD
FindMatch(
    _In_ PWBIO_CORE Core,
    _In_ const CORE_SAMPLE *Sample)
{
    PWBIO_RECORD Record, Found = NULL;
    ULONG Index;

    if (Sample->Marked)
    {
        Record = StoreFindMark(&Core->Store, &Sample->Owner, Sample->Mark);
        return Record && (Sample->Finger == WINBIO_SUBTYPE_ANY || Sample->Finger == Record->Finger) ? Record : NULL;
    }
    if (Sample->Finger != WINBIO_SUBTYPE_ANY)
        return StoreFindFinger(&Core->Store, &Sample->Owner, Sample->Finger);
    for (Index = 0; Index < Core->Store.Count; ++Index)
    {
        Record = &Core->Store.Records[Index];
        if (!StoreSameOwner(&Record->Owner, &Sample->Owner))
            continue;
        if (Found)
            return NULL;
        Found = Record;
    }
    return Found;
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
        if (Session->Operation == CoreEnroll)
            DropEnroll(Core);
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
        Core->EnrollPercent = Sample->Percent;
        Core->EnrollReady = Sample->Complete;
        Finish(Session, Core->EnrollReady ? S_OK : WINBIO_I_MORE_DATA);
        return;
    }
    if (Session->Operation == CoreLocate)
    {
        Finish(Session, S_OK);
        return;
    }
    Record = FindMatch(Core, Sample);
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

HRESULT
CoreEnrollBegin(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session,
    _In_ UCHAR Finger)
{
    ULONG Count = 0, Index;
    HRESULT Status;

    if (!IsFinger(Finger))
        return E_INVALIDARG;
    if (Core->Enroller)
        return WINBIO_E_ENROLLMENT_IN_PROGRESS;
    if (Core->Locker && Core->Locker != Session)
        return WINBIO_E_LOCK_VIOLATION;
    if (Session->Operation != CoreNothing)
        return WINBIO_E_SESSION_BUSY;
    for (Index = 0; Index < Core->Store.Count; ++Index)
        Count += StoreSameOwner(&Core->Store.Records[Index].Owner, &Session->Owner);
    if (Core->Store.Count >= STORE_LIMIT || Count >= CORE_FINGER_LIMIT)
        return WINBIO_E_DATABASE_FULL;
    Status = Core->Device->Begin(Core->Context, &Session->Owner, Finger);
    if (FAILED(Status))
        return Status;
    Core->Enroller = Session;
    Core->EnrollFinger = Finger;
    Core->EnrollReady = FALSE;
    Core->EnrollPercent = 0;
    return S_OK;
}

HRESULT
CoreEnrollCommit(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session,
    _Out_ PBOOLEAN New)
{
    HRESULT Status, Listed;

    *New = FALSE;
    if (Core->Enroller != Session || !Core->EnrollReady)
        return WINBIO_E_INVALID_OPERATION;
    Status = Core->Device->Commit(Core->Context, &Session->Owner, Core->EnrollFinger, New);
    Core->Enroller = NULL;
    Core->EnrollReady = FALSE;
    Listed = Refresh(Core, &Core->Store);
    return FAILED(Status) ? Status : Listed;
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
    _Out_writes_(CORE_FINGER_LIMIT) PUCHAR Fingers,
    _Out_ PULONG Count)
{
    ULONG Index;

    *Count = 0;
    if (!MayManage(Session, Owner))
        return E_ACCESSDENIED;
    if (Core->Enroller)
        return WINBIO_E_ENROLLMENT_IN_PROGRESS;
    for (Index = 0; Index < Core->Store.Count && *Count < CORE_FINGER_LIMIT; ++Index)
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
    HRESULT Status, Listed;

    if (Finger == WINBIO_SUBTYPE_NO_INFORMATION)
        return E_INVALIDARG;
    if (!MayManage(Session, Owner))
        return E_ACCESSDENIED;
    if (Core->Enroller)
        return WINBIO_E_ENROLLMENT_IN_PROGRESS;
    if (!StoreFindFinger(&Core->Store, Owner, WINBIO_SUBTYPE_ANY))
        return WINBIO_E_UNKNOWN_ID;
    if (!StoreFindFinger(&Core->Store, Owner, Finger))
        return WINBIO_E_DATABASE_NO_SUCH_RECORD;
    Status = Core->Device->Delete(Core->Context, Owner, Finger);
    Listed = Refresh(Core, &Core->Store);
    return FAILED(Status) ? Status : Listed;
}

HRESULT
CoreSetTrust(
    _Inout_ PWBIO_CORE Core,
    _In_opt_ const WBIO_OWNER *Owner,
    _In_ BOOLEAN Trusted)
{
    static WBIO_STORE Before;
    BOOLEAN Found = !Owner;
    ULONG Index;

    Before = Core->Store;
    for (Index = 0; Index < Core->Store.Count; ++Index)
    {
        if ((Owner && !StoreSameOwner(&Core->Store.Records[Index].Owner, Owner)) || !Core->Store.Records[Index].Marked)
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
