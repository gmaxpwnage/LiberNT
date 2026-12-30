/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the Windows Biometric Framework that need nobody to touch a sensor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <apitest.h>
#include <winbio.h>
#include <winbio_err.h>

static PWINBIO_ASYNC_RESULT Delivered;
static HANDLE Delivery;

static VOID CALLBACK OnResult(PWINBIO_ASYNC_RESULT Result)
{
    Delivered = Result;
    SetEvent(Delivery);
}

static void GetSelf(PWINBIO_IDENTITY Identity)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    HANDLE Token;
    DWORD Size;

    ZeroMemory(Identity, sizeof(*Identity));
    ok(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token), "OpenProcessToken %lu\n", GetLastError());
    ok(GetTokenInformation(Token, TokenUser, User, sizeof(Buffer), &Size), "TokenUser %lu\n", GetLastError());
    CloseHandle(Token);
    Identity->Type = WINBIO_ID_TYPE_SID;
    Identity->Value.AccountSid.Size = GetLengthSid(User->User.Sid);
    CopySid(sizeof(Identity->Value.AccountSid.Data), Identity->Value.AccountSid.Data, User->User.Sid);
}

static void TestLayout(void)
{
    ok_size_t(sizeof(WINBIO_IDENTITY), 76);
    ok_size_t(sizeof(WINBIO_UNIT_SCHEMA), 2588);
    ok_size_t(FIELD_OFFSET(WINBIO_EXTENDED_ENROLLMENT_STATUS, Specific), 24);
}

static void TestEnumeration(PSIZE_T Units)
{
    WINBIO_UNIT_SCHEMA *Unit = (PVOID)1;
    WINBIO_BSP_SCHEMA *Provider = NULL;
    WINBIO_STORAGE_SCHEMA *Storage = NULL;
    SIZE_T Count = 77;
    HRESULT Status;

    Status = WinBioEnumBiometricUnits(WINBIO_TYPE_FINGERPRINT, NULL, &Count);
    ok_hex(Status, E_POINTER);
    Status = WinBioEnumBiometricUnits(WINBIO_TYPE_FINGERPRINT, &Unit, NULL);
    ok_hex(Status, E_POINTER);
    Status = WinBioEnumBiometricUnits(0, &Unit, &Count);
    ok_hex(Status, E_INVALIDARG);

    Status = WinBioEnumBiometricUnits(WINBIO_TYPE_FINGERPRINT, &Unit, Units);
    ok_hex(Status, S_OK);
    ok(!*Units == !Unit, "%Iu units at %p\n", *Units, Unit);
    if (*Units)
    {
        ok(Unit->UnitId != 0, "no unit number\n");
        ok_hex(Unit->BiometricFactor, WINBIO_TYPE_FINGERPRINT);
        ok_hex(Unit->PoolType, WINBIO_POOL_SYSTEM);
        WinBioFree(Unit);
    }

    Status = WinBioEnumServiceProviders(WINBIO_TYPE_FINGERPRINT, &Provider, &Count);
    ok_hex(Status, S_OK);
    ok(Count >= 1 && Provider, "%Iu providers\n", Count);
    if (Provider)
        WinBioFree(Provider);
    Status = WinBioEnumDatabases(WINBIO_TYPE_FINGERPRINT, &Storage, &Count);
    ok_hex(Status, S_OK);
    if (Storage)
        WinBioFree(Storage);
    Status = WinBioFree(NULL);
    ok_hex(Status, E_POINTER);
}

static void TestHandles(void)
{
    WINBIO_IDENTITY Self;
    WINBIO_SESSION_HANDLE Session = 1;
    WINBIO_BIOMETRIC_SUBTYPE *Fingers = (PVOID)1;
    PVOID Property = (PVOID)1;
    SIZE_T Count = 77;
    HRESULT Status;

    GetSelf(&Self);
    Status = WinBioOpenSession(WINBIO_TYPE_FINGERPRINT, WINBIO_POOL_SYSTEM, WINBIO_FLAG_DEFAULT, NULL, 0, NULL, NULL);
    ok_hex(Status, E_POINTER);
    Status = WinBioOpenSession(0x80, WINBIO_POOL_SYSTEM, WINBIO_FLAG_DEFAULT, NULL, 0, NULL, &Session);
    ok(FAILED(Status), "opened a session for an unknown factor\n");
    Status = WinBioCloseSession(0);
    ok_hex(Status, E_HANDLE);
    Status = WinBioCancel(0);
    ok_hex(Status, E_HANDLE);
    Status = WinBioWait(0);
    ok_hex(Status, E_HANDLE);
    Status = WinBioIdentify(0, NULL, NULL, NULL, NULL);
    ok_hex(Status, E_HANDLE);
    Status = WinBioEnrollCapture(0, NULL);
    ok_hex(Status, E_HANDLE);
    Status = WinBioEnumEnrollments(0, 1, &Self, &Fingers, &Count);
    ok_hex(Status, E_HANDLE);
    Status = WinBioGetProperty(0, WINBIO_PROPERTY_TYPE_UNIT, WINBIO_PROPERTY_EXTENDED_ENROLLMENT_STATUS, 1, NULL,
                               WINBIO_SUBTYPE_NO_INFORMATION, &Property, &Count);
    ok_hex(Status, E_HANDLE);
    ok(Property == NULL && Count == 0, "property %p, %Iu bytes\n", Property, Count);
    Status = WinBioGetProperty(0, 9, WINBIO_PROPERTY_EXTENDED_ENROLLMENT_STATUS, 1, NULL, WINBIO_SUBTYPE_NO_INFORMATION,
                               &Property, &Count);
    ok_hex(Status, WINBIO_E_INVALID_PROPERTY_TYPE);
}

static void TestAccount(void)
{
    WINBIO_IDENTITY Self, Nobody = { WINBIO_ID_TYPE_NULL };
    WINBIO_BIOMETRIC_TYPE Factors = 0xFFFF;
    WINBIO_CREDENTIAL_STATE State = 0;
    WINBIO_SETTING_SOURCE_TYPE Source = 0;
    BOOLEAN Enabled = 7;
    WCHAR Unfinished[2] = { L'x', L'y' };
    HRESULT Status;

    GetSelf(&Self);
    Status = WinBioGetEnrolledFactors(&Self, &Factors);
    ok_hex(Status, S_OK);
    ok(!(Factors & ~WINBIO_TYPE_FINGERPRINT), "factors %lx\n", Factors);
    Status = WinBioGetEnrolledFactors(NULL, &Factors);
    ok_hex(Status, E_POINTER);
    WinBioGetEnabledSetting(&Enabled, &Source);
    ok(Enabled <= 1, "enabled %u\n", Enabled);
    ok(Source != WINBIO_SETTING_SOURCE_INVALID, "source %lu\n", Source);
    Status = WinBioGetCredentialState(Nobody, WINBIO_CREDENTIAL_PASSWORD, &State);
    ok_hex(Status, E_INVALIDARG);
    Status = WinBioSetCredential(WINBIO_CREDENTIAL_PASSWORD, NULL, 0, WINBIO_PASSWORD_GENERIC);
    ok_hex(Status, E_POINTER);
    Status = WinBioSetCredential(WINBIO_CREDENTIAL_PASSWORD, (PUCHAR)Unfinished, sizeof(Unfinished), WINBIO_PASSWORD_GENERIC);
    ok_hex(Status, E_INVALIDARG);
}

static void TestAsynchronous(SIZE_T Units)
{
    WINBIO_FRAMEWORK_HANDLE Framework = 0;
    HRESULT Status;
    DWORD Wait;

    Delivery = CreateEventW(NULL, FALSE, FALSE, NULL);
    Status = WinBioAsyncOpenFramework(WINBIO_ASYNC_NOTIFY_CALLBACK, NULL, 0, NULL, NULL, FALSE, &Framework);
    ok(FAILED(Status), "opened without a function to call\n");
    Status = WinBioAsyncOpenFramework(WINBIO_ASYNC_NOTIFY_CALLBACK, NULL, 0, OnResult, &Units, FALSE, &Framework);
    ok_hex(Status, S_OK);
    if (FAILED(Status))
        return;
    Status = WinBioAsyncEnumBiometricUnits(Framework, WINBIO_TYPE_FINGERPRINT);
    ok_hex(Status, S_OK);
    Wait = WaitForSingleObject(Delivery, 10000);
    ok(Wait == WAIT_OBJECT_0, "no result came\n");
    if (Wait == WAIT_OBJECT_0)
    {
        ok_hex(Delivered->ApiStatus, S_OK);
        ok_hex(Delivered->Operation, WINBIO_OPERATION_ENUM_BIOMETRIC_UNITS);
        ok(Delivered->UserData == &Units, "user data %p\n", Delivered->UserData);
        ok(Delivered->Parameters.EnumBiometricUnits.UnitCount == Units, "%Iu units, expected %Iu\n",
           Delivered->Parameters.EnumBiometricUnits.UnitCount, Units);
        WinBioFree(Delivered);
    }
    Status = WinBioCloseFramework(Framework);
    ok_hex(Status, S_OK);
    Wait = WaitForSingleObject(Delivery, 10000);
    ok(Wait == WAIT_OBJECT_0, "no word of the end\n");
    if (Wait == WAIT_OBJECT_0)
    {
        ok_hex(Delivered->Operation, WINBIO_OPERATION_CLOSE_FRAMEWORK);
        WinBioFree(Delivered);
    }
    Status = WinBioCloseFramework(Framework);
    ok_hex(Status, E_HANDLE);
    CloseHandle(Delivery);
}

static void TestEnrollment(void)
{
    PWINBIO_EXTENDED_ENROLLMENT_STATUS State = NULL;
    WINBIO_SESSION_HANDLE Session = 0;
    HRESULT Status;
    SIZE_T Size;

    Status = WinBioOpenSession(WINBIO_TYPE_FINGERPRINT, WINBIO_POOL_SYSTEM, WINBIO_FLAG_DEFAULT, NULL, 0, WINBIO_DB_DEFAULT, &Session);
    ok_hex(Status, S_OK);
    if (FAILED(Status))
        return;
    Status = WinBioEnrollCapture(Session, NULL);
    ok_hex(Status, WINBIO_E_INVALID_OPERATION);
    Status = WinBioEnrollBegin(Session, WINBIO_SUBTYPE_NO_INFORMATION, 1);
    ok_hex(Status, E_INVALIDARG);
    Status = WinBioGetProperty(Session, WINBIO_PROPERTY_TYPE_UNIT, WINBIO_PROPERTY_EXTENDED_ENROLLMENT_STATUS, 1, NULL,
                               WINBIO_SUBTYPE_NO_INFORMATION, (PVOID *)&State, &Size);
    ok_hex(Status, S_OK);
    if (SUCCEEDED(Status))
    {
        ok_size_t(Size, sizeof(*State));
        ok_hex(State->TemplateStatus, WINBIO_E_INVALID_OPERATION);
        WinBioFree(State);
    }
    Status = WinBioCloseSession(Session);
    ok_hex(Status, S_OK);
    Status = WinBioCloseSession(Session);
    ok_hex(Status, E_HANDLE);
}

START_TEST(Session)
{
    SIZE_T Units = 0;

    TestLayout();
    TestEnumeration(&Units);
    TestHandles();
    TestAccount();
    TestAsynchronous(Units);
    if (Units)
        TestEnrollment();
    else
        skip("No fingerprint sensor\n");
}
