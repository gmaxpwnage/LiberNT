/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Whom a touch belongs to, enrollment, the right to sign in and the lockout
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <string.h>
#include <hostcheck.h>
#include "base/services/wbiosrvc/store.c"
#include "base/services/wbiosrvc/core.c"

#define ROOM 5
#define THUMB 0xF5
#define INDEX 0xF6

static WBIO_CORE Core;
static CORE_SESSION Alice, Bob, Screen, Other;
static ULONG Templates[ROOM], Count, NextTemplate, Discards;
static BOOL Enrolling;
static HRESULT SaveStatus, BeginStatus, CommitStatus;
static WBIO_STORE Saved;

static HRESULT Begin(PVOID Context)
{
    (void)Context;
    HOST_CHECK(!Enrolling);
    if (SUCCEEDED(BeginStatus))
        Enrolling = TRUE;
    return BeginStatus;
}

static HRESULT Commit(PVOID Context, PULONG Template)
{
    (void)Context;
    HOST_CHECK(Enrolling);
    Enrolling = FALSE;
    if (FAILED(CommitStatus))
        return CommitStatus;
    *Template = Templates[Count++] = NextTemplate++;
    return S_OK;
}

static HRESULT Discard(PVOID Context)
{
    (void)Context;
    HOST_CHECK(Enrolling);
    Enrolling = FALSE;
    ++Discards;
    return S_OK;
}

static HRESULT List(PVOID Context, PULONG Found, ULONG Limit, PULONG Number, PULONG Room)
{
    (void)Context, (void)Limit;
    memcpy(Found, Templates, Count * sizeof(ULONG));
    *Number = Count;
    *Room = ROOM;
    return S_OK;
}

static HRESULT Delete(PVOID Context, ULONG Template)
{
    ULONG Index;

    (void)Context;
    HOST_CHECK(!Enrolling);
    for (Index = 0; Index < Count && Templates[Index] != Template; ++Index);
    HOST_CHECK(Index < Count);
    if (Index < Count)
        Templates[Index] = Templates[--Count];
    return S_OK;
}

static HRESULT Save(PVOID Context, const WBIO_STORE *Store)
{
    (void)Context;
    if (SUCCEEDED(SaveStatus))
        Saved = *Store;
    return SaveStatus;
}

static const CORE_DEVICE Device = { Begin, Commit, Discard, List, Delete, Save };

static void MakeSession(PCORE_SESSION Session, UCHAR Number, CORE_FOCUS Focus, BOOLEAN Administrator)
{
    memset(Session, 0, sizeof(*Session));
    Session->Owner.Size = 28;
    memset(Session->Owner.Sid, Number, 28);
    Session->Focus = Focus;
    Session->Administrator = Administrator;
    CoreAddSession(&Core, Session);
}

static void Reset(void)
{
    memset(&Core, 0, sizeof(Core));
    memset(&Saved, 0, sizeof(Saved));
    Core.Device = &Device;
    Count = Discards = 0;
    NextTemplate = 100;
    Enrolling = FALSE;
    SaveStatus = BeginStatus = CommitStatus = S_OK;
    MakeSession(&Alice, 1, CoreWindowFocus, FALSE);
    MakeSession(&Bob, 2, CoreNoFocus, FALSE);
}

static HRESULT End(PCORE_SESSION Session)
{
    HOST_CHECK(Session->Done);
    Session->Operation = CoreNothing;
    Session->Done = FALSE;
    return Session->Result.Status;
}

static void Touch(PCORE_SESSION Session, ULONG Template, ULONG Reject, ULONG Remaining, ULONGLONG Now)
{
    CORE_SAMPLE Sample = { S_OK, Reject, Template, Remaining };

    CoreTouch(&Core, Session, &Sample, Now);
}

static HRESULT Capture(PCORE_SESSION Session, ULONG Template, ULONG Reject, ULONG Remaining, UCHAR Purpose)
{
    HRESULT Status = CoreStart(&Core, Session, CoreEnroll, NULL, 0);

    if (FAILED(Status))
        return Status;
    HOST_CHECK(CorePrepare(&Core, Session) == Purpose);
    if (Session->Done)
        return End(Session);
    Touch(Session, Template, Reject, Remaining, 0);
    return End(Session);
}

static HRESULT Enroll(PCORE_SESSION Session, UCHAR Finger, PBOOLEAN New)
{
    HRESULT Status = CoreEnrollBegin(&Core, Session, Finger);

    if (FAILED(Status))
        return Status;
    if (!Core.EnrollChecked)
        HOST_CHECK(Capture(Session, 0, 0, 0, WINBIO_PURPOSE_IDENTIFY) == WINBIO_I_MORE_DATA);
    HOST_CHECK(Capture(Session, 0, 0, 1, WINBIO_PURPOSE_ENROLL) == WINBIO_I_MORE_DATA);
    HOST_CHECK(Capture(Session, 0, 0, 0, WINBIO_PURPOSE_ENROLL) == S_OK);
    return CoreEnrollCommit(&Core, Session, New);
}

static HRESULT Identify(PCORE_SESSION Session, ULONG Template)
{
    HRESULT Status = CoreStart(&Core, Session, CoreIdentify, NULL, 0);

    if (FAILED(Status))
        return Status;
    HOST_CHECK(CorePrepare(&Core, Session) == WINBIO_PURPOSE_IDENTIFY);
    Touch(Session, Template, 0, 0, 0);
    return End(Session);
}

static HRESULT Verify(PCORE_SESSION Session, const WBIO_OWNER *Claim, UCHAR Finger, ULONG Template, ULONGLONG Now)
{
    HRESULT Status = CoreStart(&Core, Session, CoreVerify, Claim, Finger);

    if (FAILED(Status))
        return Status;
    Touch(Session, Template, 0, 0, Now);
    return End(Session);
}

static void TestEnroll(void)
{
    UCHAR Fingers[STORE_LIMIT];
    BOOLEAN New = 9;
    ULONG Number;

    Reset();
    HOST_CHECK(CoreEnrollBegin(&Core, &Alice, 0) == E_INVALIDARG);
    HOST_CHECK(CoreEnrollBegin(&Core, &Alice, 0xFF) == E_INVALIDARG);
    HOST_CHECK(CoreEnrollBegin(&Core, &Alice, 11) == E_INVALIDARG);
    HOST_CHECK(CoreStart(&Core, &Alice, CoreEnroll, NULL, 0) == WINBIO_E_INVALID_OPERATION);
    HOST_CHECK(CoreEnrollCommit(&Core, &Alice, &New) == WINBIO_E_INVALID_OPERATION && !New);
    HOST_CHECK(CoreEnrollDiscard(&Core, &Alice) == WINBIO_E_INVALID_OPERATION);
    HOST_CHECK(CoreEnumerate(&Core, &Alice, &Alice.Owner, Fingers, &Number) == WINBIO_E_UNKNOWN_ID && !Number);

    HOST_CHECK(CoreEnrollBegin(&Core, &Alice, THUMB) == S_OK);
    HOST_CHECK(CoreEnrollBegin(&Core, &Bob, THUMB) == WINBIO_E_ENROLLMENT_IN_PROGRESS);
    HOST_CHECK(CoreStart(&Core, &Bob, CoreIdentify, NULL, 0) == WINBIO_E_ENROLLMENT_IN_PROGRESS);
    HOST_CHECK(CoreEnrollCommit(&Core, &Alice, &New) == WINBIO_E_INVALID_OPERATION);
    HOST_CHECK(CoreEnrollCommit(&Core, &Bob, &New) == WINBIO_E_INVALID_OPERATION);
    HOST_CHECK(Capture(&Alice, 0, WINBIO_FP_POOR_QUALITY, 9, WINBIO_PURPOSE_ENROLL) == WINBIO_E_BAD_CAPTURE);
    HOST_CHECK(Alice.Result.Reject == WINBIO_FP_POOR_QUALITY && !Core.EnrollPercent);
    HOST_CHECK(Capture(&Alice, 0, 0, 3, WINBIO_PURPOSE_ENROLL) == WINBIO_I_MORE_DATA && Core.EnrollPercent == 25);
    HOST_CHECK(Capture(&Alice, 0, 0, 1, WINBIO_PURPOSE_ENROLL) == WINBIO_I_MORE_DATA && Core.EnrollPercent == 75);
    HOST_CHECK(Capture(&Alice, 0, 0, 0, WINBIO_PURPOSE_ENROLL) == S_OK && Core.EnrollPercent == 100);
    HOST_CHECK(CoreStart(&Core, &Alice, CoreEnroll, NULL, 0) == WINBIO_E_INVALID_OPERATION);
    HOST_CHECK(CoreEnrollCommit(&Core, &Alice, &New) == S_OK && New);
    HOST_CHECK(Saved.Count == 1 && Saved.Records[0].Template == 100 && Saved.Records[0].Finger == THUMB && !Saved.Records[0].Trusted);
    HOST_CHECK(CoreEnumerate(&Core, &Alice, &Alice.Owner, Fingers, &Number) == S_OK && Number == 1 && Fingers[0] == THUMB);
    HOST_CHECK(CoreEnumerate(&Core, &Bob, &Alice.Owner, Fingers, &Number) == E_ACCESSDENIED);

    HOST_CHECK(CoreEnrollBegin(&Core, &Bob, THUMB) == S_OK);
    HOST_CHECK(Capture(&Bob, 100, 0, 0, WINBIO_PURPOSE_IDENTIFY) == WINBIO_E_DUPLICATE_TEMPLATE);
    HOST_CHECK(!Core.Enroller && !Enrolling && Count == 1);
    HOST_CHECK(CoreEnrollBegin(&Core, &Alice, INDEX) == S_OK);
    HOST_CHECK(Capture(&Alice, 100, 0, 0, WINBIO_PURPOSE_IDENTIFY) == WINBIO_E_DUPLICATE_TEMPLATE);

    HOST_CHECK(CoreEnrollBegin(&Core, &Alice, THUMB) == S_OK);
    HOST_CHECK(Capture(&Alice, 100, 0, 0, WINBIO_PURPOSE_IDENTIFY) == WINBIO_I_MORE_DATA);
    HOST_CHECK(Capture(&Alice, 0, 0, 0, WINBIO_PURPOSE_ENROLL) == S_OK);
    HOST_CHECK(CoreEnrollCommit(&Core, &Alice, &New) == S_OK && !New);
    HOST_CHECK(Count == 1 && Templates[0] == 101 && Saved.Count == 1 && Saved.Records[0].Template == 101);

    HOST_CHECK(CoreEnrollBegin(&Core, &Alice, INDEX) == S_OK);
    HOST_CHECK(Capture(&Alice, 0, 0, 0, WINBIO_PURPOSE_IDENTIFY) == WINBIO_I_MORE_DATA);
    BeginStatus = WINBIO_E_DEVICE_FAILURE;
    HOST_CHECK(Capture(&Alice, 0, 0, 0, 0) == WINBIO_E_DEVICE_FAILURE);
    BeginStatus = S_OK;
    HOST_CHECK(Capture(&Alice, 0, 0, 2, WINBIO_PURPOSE_ENROLL) == WINBIO_I_MORE_DATA && Enrolling);
    HOST_CHECK(CoreEnrollDiscard(&Core, &Bob) == WINBIO_E_INVALID_OPERATION && Enrolling);
    HOST_CHECK(CoreEnrollDiscard(&Core, &Alice) == S_OK && !Enrolling && Discards == 1);
}

static void TestEnrollFailures(void)
{
    BOOLEAN New;
    ULONG Index;

    Reset();
    HOST_CHECK(Enroll(&Alice, THUMB, &New) == S_OK);
    SaveStatus = E_FAIL;
    HOST_CHECK(Enroll(&Alice, INDEX, &New) == WINBIO_E_DATABASE_WRITE_ERROR && !New);
    HOST_CHECK(Count == 1 && Core.Store.Count == 1 && Core.Store.Records[0].Template == 100);
    HOST_CHECK(Enroll(&Alice, THUMB, &New) == WINBIO_E_DATABASE_WRITE_ERROR);
    HOST_CHECK(Count == 1 && Templates[0] == 100 && Core.Store.Records[0].Template == 100);
    HOST_CHECK(CoreDelete(&Core, &Alice, &Alice.Owner, THUMB) == WINBIO_E_DATABASE_WRITE_ERROR && Core.Store.Count == 1 && Count == 1);
    HOST_CHECK(CoreSetTrust(&Core, &Alice.Owner, TRUE) == WINBIO_E_DATABASE_WRITE_ERROR && !CoreIsTrusted(&Core, &Alice.Owner));
    SaveStatus = S_OK;
    CommitStatus = WINBIO_E_DEVICE_FAILURE;
    HOST_CHECK(Enroll(&Alice, INDEX, &New) == WINBIO_E_DEVICE_FAILURE && !Core.Enroller && Core.Store.Count == 1);
    CommitStatus = S_OK;

    Templates[Count++] = 77;
    Templates[Count++] = 78;
    for (Index = 1; Index < ROOM; ++Index)
        HOST_CHECK(Enroll(&Alice, (UCHAR)(THUMB + Index), &New) == S_OK && New);
    HOST_CHECK(Count == ROOM && Core.Store.Count == ROOM);
    HOST_CHECK(CoreEnrollBegin(&Core, &Alice, THUMB) == WINBIO_E_DATABASE_FULL);
    HOST_CHECK(CoreEnrollBegin(&Core, &Bob, THUMB) == WINBIO_E_DATABASE_FULL && !Core.Enroller);
}

static void TestTurns(void)
{
    BOOLEAN New;

    Reset();
    MakeSession(&Other, 3, CoreWindowFocus, FALSE);
    HOST_CHECK(!CoreNext(&Core));
    HOST_CHECK(CoreStart(&Core, &Bob, CoreIdentify, NULL, 0) == S_OK);
    HOST_CHECK(!CoreNext(&Core));
    HOST_CHECK(CoreStart(&Core, &Alice, CoreIdentify, NULL, 0) == S_OK);
    HOST_CHECK(CoreStart(&Core, &Alice, CoreIdentify, NULL, 0) == WINBIO_E_SESSION_BUSY);
    HOST_CHECK(CoreNext(&Core) == &Alice);
    HOST_CHECK(CoreStart(&Core, &Other, CoreLocate, NULL, 0) == S_OK);
    HOST_CHECK(CoreNext(&Core) == &Other);
    Bob.Focus = CoreWindowFocus;
    HOST_CHECK(CoreNext(&Core) == &Other);
    Touch(&Other, 0, 0, 0, 0);
    HOST_CHECK(CoreNext(&Core) == &Alice);
    HOST_CHECK(End(&Other) == S_OK);

    MakeSession(&Screen, 18, CoreManualFocus, TRUE);
    HOST_CHECK(!CoreNext(&Core));
    HOST_CHECK(CoreStart(&Core, &Screen, CoreIdentify, NULL, 0) == S_OK);
    HOST_CHECK(CoreNext(&Core) == &Screen);
    CoreCancel(&Screen);
    HOST_CHECK(End(&Screen) == WINBIO_E_CANCELED);
    HOST_CHECK(!CoreNext(&Core));
    CoreRemoveSession(&Core, &Screen);
    HOST_CHECK(CoreNext(&Core) == &Alice);
    CoreCancel(&Alice);
    CoreCancel(&Alice);
    HOST_CHECK(End(&Alice) == WINBIO_E_CANCELED);
    CoreCancel(&Alice);
    HOST_CHECK(!Alice.Done);
    HOST_CHECK(CoreNext(&Core) == &Bob);
    CoreRemoveSession(&Core, &Bob);
    HOST_CHECK(!CoreNext(&Core));

    HOST_CHECK(CoreEnrollBegin(&Core, &Alice, THUMB) == S_OK);
    HOST_CHECK(Capture(&Alice, 0, 0, 2, WINBIO_PURPOSE_ENROLL) == WINBIO_I_MORE_DATA);
    HOST_CHECK(CoreStart(&Core, &Alice, CoreEnroll, NULL, 0) == S_OK);
    MakeSession(&Screen, 18, CoreManualFocus, TRUE);
    HOST_CHECK(CoreStart(&Core, &Screen, CoreIdentify, NULL, 0) == S_OK);
    HOST_CHECK(End(&Alice) == WINBIO_E_CANCELED && !Core.Enroller && !Enrolling && Discards == 1);
    HOST_CHECK(CoreEnrollCommit(&Core, &Alice, &New) == WINBIO_E_INVALID_OPERATION);
    CoreRemoveSession(&Core, &Screen);

    HOST_CHECK(CoreEnrollBegin(&Core, &Alice, THUMB) == S_OK);
    HOST_CHECK(Capture(&Alice, 0, 0, 2, WINBIO_PURPOSE_ENROLL) == WINBIO_I_MORE_DATA);
    CoreRemoveSession(&Core, &Alice);
    HOST_CHECK(!Core.Enroller && !Enrolling && Discards == 2);
}

static void TestLock(void)
{
    Reset();
    Bob.Focus = CoreWindowFocus;
    HOST_CHECK(CoreLock(&Core, &Alice) == S_OK && CoreLock(&Core, &Alice) == WINBIO_E_LOCK_VIOLATION);
    HOST_CHECK(CoreLock(&Core, &Bob) == S_FALSE);
    CoreUnlock(&Core, &Bob);
    HOST_CHECK(CoreLock(&Core, &Bob) == S_FALSE);
    HOST_CHECK(CoreEnrollBegin(&Core, &Bob, THUMB) == WINBIO_E_LOCK_VIOLATION);
    HOST_CHECK(CoreStart(&Core, &Bob, CoreIdentify, NULL, 0) == S_OK && !CoreNext(&Core));
    HOST_CHECK(CoreStart(&Core, &Alice, CoreIdentify, NULL, 0) == S_OK && CoreNext(&Core) == &Alice);
    MakeSession(&Screen, 18, CoreManualFocus, TRUE);
    HOST_CHECK(CoreStart(&Core, &Screen, CoreIdentify, NULL, 0) == S_OK && CoreNext(&Core) == &Screen);
    CoreRemoveSession(&Core, &Screen);
    CoreCancel(&Alice);
    HOST_CHECK(End(&Alice) == WINBIO_E_CANCELED);
    CoreRemoveSession(&Core, &Alice);
    HOST_CHECK(CoreNext(&Core) == &Bob);
    CoreCancel(&Bob);
    HOST_CHECK(End(&Bob) == WINBIO_E_CANCELED);
    HOST_CHECK(CoreEnrollBegin(&Core, &Bob, THUMB) == S_OK);
    HOST_CHECK(CoreLock(&Core, &Bob) == WINBIO_E_ENROLLMENT_IN_PROGRESS);
}

static void TestSignIn(void)
{
    ULONG Index;
    BOOLEAN New;

    Reset();
    MakeSession(&Screen, 18, CoreManualFocus, TRUE);
    HOST_CHECK(Enroll(&Alice, THUMB, &New) == S_OK);
    HOST_CHECK(Identify(&Screen, 100) == WINBIO_E_CRED_PROV_NO_CREDENTIAL);
    HOST_CHECK(CoreSetTrust(&Core, &Bob.Owner, TRUE) == WINBIO_E_UNKNOWN_ID);
    HOST_CHECK(!CoreIsTrusted(&Core, &Alice.Owner));
    HOST_CHECK(CoreSetTrust(&Core, &Alice.Owner, TRUE) == S_OK && CoreIsTrusted(&Core, &Alice.Owner) && Saved.Records[0].Trusted);
    HOST_CHECK(Identify(&Screen, 100) == S_OK && StoreSameOwner(&Screen.Result.Owner, &Alice.Owner) && Screen.Result.Finger == THUMB);

    /* A finger that a program added later must not open the account */
    HOST_CHECK(Enroll(&Alice, INDEX, &New) == S_OK);
    HOST_CHECK(CoreIsTrusted(&Core, &Alice.Owner));
    HOST_CHECK(Identify(&Screen, 101) == WINBIO_E_CRED_PROV_NO_CREDENTIAL);
    HOST_CHECK(Enroll(&Alice, THUMB, &New) == S_OK && !New);
    HOST_CHECK(Identify(&Screen, 102) == WINBIO_E_CRED_PROV_NO_CREDENTIAL);
    HOST_CHECK(CoreSetTrust(&Core, &Alice.Owner, TRUE) == S_OK);

    for (Index = 0; Index < 20; ++Index)
        HOST_CHECK(Identify(&Alice, 0) == WINBIO_E_UNKNOWN_ID);
    HOST_CHECK(!Core.Failures);
    for (Index = 1; Index < CORE_FAILURE_LIMIT; ++Index)
        HOST_CHECK(Identify(&Screen, 0) == WINBIO_E_UNKNOWN_ID);
    HOST_CHECK(Identify(&Screen, 102) == S_OK && !Core.Failures);
    HOST_CHECK(CoreStart(&Core, &Screen, CoreIdentify, NULL, 0) == S_OK);
    Touch(&Screen, 0, WINBIO_FP_TOO_FAST, 0, 0);
    HOST_CHECK(End(&Screen) == WINBIO_E_BAD_CAPTURE && !Core.Failures);
    for (Index = 1; Index < CORE_FAILURE_LIMIT; ++Index)
        HOST_CHECK(Identify(&Screen, 555) == WINBIO_E_UNKNOWN_ID);
    HOST_CHECK(Identify(&Screen, 0) == WINBIO_E_CRED_PROV_SECURITY_LOCKOUT);
    HOST_CHECK(Identify(&Screen, 102) == WINBIO_E_CRED_PROV_SECURITY_LOCKOUT && !Screen.Done);
    HOST_CHECK(Verify(&Alice, &Alice.Owner, 0xFF, 102, 0) == WINBIO_E_CRED_PROV_SECURITY_LOCKOUT);
    HOST_CHECK(Identify(&Alice, 102) == S_OK && Core.Failures == CORE_FAILURE_LIMIT);
    Core.Failures = 0;
    HOST_CHECK(Identify(&Screen, 102) == S_OK);
    HOST_CHECK(CoreSetTrust(&Core, NULL, FALSE) == S_OK && !CoreIsTrusted(&Core, &Alice.Owner));
    HOST_CHECK(Identify(&Screen, 102) == WINBIO_E_CRED_PROV_NO_CREDENTIAL);
}

static void TestVerify(void)
{
    WBIO_OWNER None = { 0 };
    ULONG Index;
    BOOLEAN New;

    Reset();
    HOST_CHECK(Enroll(&Alice, THUMB, &New) == S_OK);
    HOST_CHECK(Enroll(&Bob, INDEX, &New) == S_OK);
    HOST_CHECK(Verify(&Alice, NULL, 0xFF, 100, 0) == E_INVALIDARG);
    HOST_CHECK(Verify(&Alice, &None, 0xFF, 100, 0) == E_INVALIDARG);
    HOST_CHECK(Verify(&Alice, &Alice.Owner, 0, 100, 0) == E_INVALIDARG);
    HOST_CHECK(Verify(&Alice, &Alice.Owner, 0xFF, 100, 0) == S_OK && Alice.Result.Match);
    HOST_CHECK(!CoreTakeProof(&Alice, 0));
    HOST_CHECK(CoreSetTrust(&Core, &Alice.Owner, TRUE) == S_OK);
    HOST_CHECK(Verify(&Alice, &Alice.Owner, THUMB, 100, 5000) == S_OK && Alice.Result.Match);
    HOST_CHECK(CoreTakeProof(&Alice, 5000));
    HOST_CHECK(!CoreTakeProof(&Alice, 5000));
    HOST_CHECK(Verify(&Alice, &Alice.Owner, THUMB, 100, 5000) == S_OK);
    HOST_CHECK(!CoreTakeProof(&Alice, 5001 + CORE_PROOF_MILLISECONDS));
    HOST_CHECK(Verify(&Alice, &Alice.Owner, THUMB, 100, 5000) == S_OK);
    HOST_CHECK(Verify(&Alice, &Alice.Owner, THUMB, 101, 5000) == WINBIO_E_NO_MATCH && !Alice.Result.Match && !Alice.Result.Owner.Size);
    HOST_CHECK(!CoreTakeProof(&Alice, 5000));
    HOST_CHECK(Verify(&Alice, &Alice.Owner, INDEX, 100, 0) == WINBIO_E_NO_MATCH);
    HOST_CHECK(Core.Failures == 2);
    HOST_CHECK(CoreSetTrust(&Core, &Bob.Owner, TRUE) == S_OK);
    HOST_CHECK(Verify(&Alice, &Bob.Owner, 0xFF, 101, 0) == S_OK && Alice.Result.Match);
    HOST_CHECK(!CoreTakeProof(&Alice, 0) && Core.Failures == 2);
    for (Index = 0; Index < 9; ++Index)
        HOST_CHECK(Verify(&Alice, &Bob.Owner, 0xFF, 100, 0) == WINBIO_E_NO_MATCH);
    HOST_CHECK(Core.Failures == 2);
}

static void TestDelete(void)
{
    BOOLEAN New;

    Reset();
    MakeSession(&Screen, 18, CoreNoFocus, TRUE);
    HOST_CHECK(CoreDelete(&Core, &Alice, &Alice.Owner, 0xFF) == WINBIO_E_UNKNOWN_ID);
    HOST_CHECK(Enroll(&Alice, THUMB, &New) == S_OK && Enroll(&Alice, INDEX, &New) == S_OK && Enroll(&Bob, THUMB, &New) == S_OK);
    HOST_CHECK(CoreDelete(&Core, &Alice, &Alice.Owner, 0) == E_INVALIDARG);
    HOST_CHECK(CoreDelete(&Core, &Bob, &Alice.Owner, THUMB) == E_ACCESSDENIED);
    HOST_CHECK(CoreDelete(&Core, &Alice, &Alice.Owner, 0xF9) == WINBIO_E_DATABASE_NO_SUCH_RECORD);
    HOST_CHECK(CoreEnrollBegin(&Core, &Bob, INDEX) == S_OK);
    HOST_CHECK(CoreDelete(&Core, &Alice, &Alice.Owner, THUMB) == WINBIO_E_ENROLLMENT_IN_PROGRESS);
    HOST_CHECK(CoreEnrollDiscard(&Core, &Bob) == S_OK && !Discards);
    HOST_CHECK(CoreDelete(&Core, &Alice, &Alice.Owner, THUMB) == S_OK && Count == 2 && Saved.Count == 2);
    HOST_CHECK(Identify(&Alice, 100) == WINBIO_E_UNKNOWN_ID && Identify(&Alice, 101) == S_OK);
    HOST_CHECK(CoreDelete(&Core, &Screen, &Alice.Owner, 0xFF) == S_OK && Count == 1 && Templates[0] == 102 && Saved.Count == 1);
}

static void TestLostTemplates(void)
{
    BOOLEAN New;

    Reset();
    HOST_CHECK(Enroll(&Alice, THUMB, &New) == S_OK && Enroll(&Alice, INDEX, &New) == S_OK);
    HOST_CHECK(CoreSetTrust(&Core, &Alice.Owner, TRUE) == S_OK);
    Templates[0] = Templates[1];
    Count = 1;
    NextTemplate = 100;
    HOST_CHECK(Enroll(&Bob, THUMB, &New) == S_OK && New && Saved.Count == 2);
    HOST_CHECK(Identify(&Alice, 100) == S_OK && StoreSameOwner(&Alice.Result.Owner, &Bob.Owner));
    HOST_CHECK(Identify(&Alice, 101) == S_OK && StoreSameOwner(&Alice.Result.Owner, &Alice.Owner));

    Count = 0;
    SaveStatus = E_FAIL;
    HOST_CHECK(CoreEnrollBegin(&Core, &Bob, INDEX) == WINBIO_E_DATABASE_WRITE_ERROR && Core.Store.Count == 2 && !Core.Enroller);
}

int main(void)
{
    TestEnroll();
    TestEnrollFailures();
    TestTurns();
    TestLock();
    TestSignIn();
    TestVerify();
    TestDelete();
    TestLostTemplates();
    return HOST_CHECK_DONE();
}
