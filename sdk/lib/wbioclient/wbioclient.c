/*
 * PROJECT:     LiberNT Windows Biometric Service client library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls to the biometric service
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <libernt/libs/wbioclient/wbioclient.h>

HRESULT
WbioConnect(
    _Out_ RPC_BINDING_HANDLE *Binding)
{
    static WCHAR Protocol[] = L"ncalrpc", Endpoint[] = WBIO_ENDPOINT;
    RPC_WSTR Address;
    RPC_STATUS Error;

    *Binding = NULL;
    Error = RpcStringBindingComposeW(NULL, Protocol, NULL, Endpoint, NULL, &Address);
    if (Error != RPC_S_OK)
        return HRESULT_FROM_WIN32(Error);
    Error = RpcBindingFromStringBindingW(Address, Binding);
    RpcStringFreeW(&Address);
    return HRESULT_FROM_WIN32(Error);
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
