/*
 * PROJECT:     LiberNT Windows Biometric Service client library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Ask the user for a finger on behalf of a program
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* A module that asks includes consent.rc and the isolation aware manifest */
#define IDS_CONSENT_TITLE           32001
#define IDS_CONSENT_HEADING         32002
#define IDS_CONSENT_TOUCH           32003
#define IDS_CONSENT_UNKNOWN         32004
#define IDS_CONSENT_REJECTED        32005

#ifndef RC_INVOKED

#include <libernt/libs/wbioclient/wbioclient.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Whether the user of this process has a finger that may stand for the password */
HRESULT
WbioCheckConsent(VOID);

/* Leaves a session that has the proof for one use. The caller closes it. */
HRESULT
WbioAskConsent(
    _In_ HINSTANCE Module,
    _In_opt_ HWND Owner,
    _In_opt_ PCWSTR Message,
    _Out_ WBIO_SESSION *Session);

VOID
WbioEndConsent(
    _Inout_ WBIO_SESSION *Session);

#ifdef __cplusplus
}
#endif

#endif
