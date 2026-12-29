/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Stands for the generated header of the Phone Service's interface
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#undef RpcTryExcept
#undef RpcExcept
#undef RpcEndExcept
#undef RpcExceptionCode
#undef __RPC_USER
#undef __RPC_FAR
typedef void *RPC_BINDING_HANDLE;
typedef WCHAR *RPC_WSTR;
#define RpcTryExcept
#define RpcExcept(Expression) if (0)
#define RpcEndExcept
#define RpcExceptionCode() 0
#define RpcStringBindingComposeW(...) 1
#define RpcBindingFromStringBindingW(...) 1
#define RpcStringFreeW(...) ((void)0)
#define RpcBindingFree(...) ((void)0)
#undef RPC_S_OK
#define RPC_S_OK 0
#define __RPC_FAR
#define __RPC_USER
