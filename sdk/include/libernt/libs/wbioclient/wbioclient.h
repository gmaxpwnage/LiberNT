/*
 * PROJECT:     LiberNT Windows Biometric Service client library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls to the biometric service
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <rpc.h>
#include <wbiosrvc_c.h>
#include <winbio_types.h>

/* The service runs whenever there is a sensor */
#define WBIO_NO_SERVICE             HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE)

#define WBIO_CALL(Status, Call) \
    RpcTryExcept \
    { \
        (Status) = (Call); \
    } \
    RpcExcept(EXCEPTION_EXECUTE_HANDLER) \
    { \
        (Status) = HRESULT_FROM_WIN32(RpcExceptionCode()); \
    } \
    RpcEndExcept

#ifdef __cplusplus
extern "C" {
#endif

HRESULT
WbioConnect(
    _Out_ RPC_BINDING_HANDLE *Binding);

#ifdef __cplusplus
}
#endif
