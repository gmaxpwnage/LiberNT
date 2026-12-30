/* WinRT Windows.Security.Credentials.UI Implementation
 *
 * Copyright (C) 2023 Mohamad Al-Jaf
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "initguid.h"
#include "private.h"
#include "winbio_err.h"
#include <libernt/libs/wbioclient/consent.h>

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(credentials);

static HINSTANCE module;

struct user_consent_verifier_statics
{
    IActivationFactory IActivationFactory_iface;
    IUserConsentVerifierStatics IUserConsentVerifierStatics_iface;
    IUserConsentVerifierInterop IUserConsentVerifierInterop_iface;
    LONG ref;
};

static inline struct user_consent_verifier_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct user_consent_verifier_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct user_consent_verifier_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IUserConsentVerifierInterop ))
    {
        *out = &impl->IUserConsentVerifierInterop_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IUserConsentVerifierStatics ))
    {
        *out = &impl->IUserConsentVerifierStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct user_consent_verifier_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct user_consent_verifier_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( user_consent_verifier_statics, IUserConsentVerifierStatics, struct user_consent_verifier_statics, IActivationFactory_iface )

static UserConsentVerifierAvailability availability_from_hresult( HRESULT hr )
{
    switch (hr)
    {
    case S_OK:
        return UserConsentVerifierAvailability_Available;
    case WINBIO_E_CRED_PROV_NO_CREDENTIAL:
        return UserConsentVerifierAvailability_NotConfiguredForUser;
    case WINBIO_E_DISABLED:
    case WINBIO_E_CRED_PROV_DISABLED:
        return UserConsentVerifierAvailability_DisabledByPolicy;
    case WINBIO_E_ENROLLMENT_IN_PROGRESS:
    case WINBIO_E_LOCK_VIOLATION:
        return UserConsentVerifierAvailability_DeviceBusy;
    }
    return UserConsentVerifierAvailability_DeviceNotPresent;
}

/* What to ask, for the thread that shows the question */
struct consent_request
{
    IUnknown IUnknown_iface;
    LONG ref;
    HWND owner;
    HSTRING message;
};

static HRESULT WINAPI consent_request_QueryInterface( IUnknown *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown )) return E_NOINTERFACE;
    IUnknown_AddRef( iface );
    *out = iface;
    return S_OK;
}

static ULONG WINAPI consent_request_AddRef( IUnknown *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct consent_request, IUnknown_iface )->ref );
}

static ULONG WINAPI consent_request_Release( IUnknown *iface )
{
    struct consent_request *impl = CONTAINING_RECORD( iface, struct consent_request, IUnknown_iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->message );
        free( impl );
    }
    return ref;
}

static const struct IUnknownVtbl consent_request_vtbl =
{
    consent_request_QueryInterface,
    consent_request_AddRef,
    consent_request_Release,
};

static HRESULT request_verification_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct consent_request *request = CONTAINING_RECORD( param, struct consent_request, IUnknown_iface );
    WBIO_SESSION session;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;

    hr = WbioAskConsent( module, request->owner, WindowsGetStringRawBuffer( request->message, NULL ), &session );
    if (SUCCEEDED(hr))
    {
        WBIO_CALL( hr, WbioTakeProof( session ) );
        WbioEndConsent( &session );
        /* A finger that its user has not yet set up to stand for the password */
        if (hr == S_FALSE) hr = WINBIO_E_CRED_PROV_NO_CREDENTIAL;
    }

    result->vt = VT_UI4;
    if (hr == S_OK) result->ulVal = UserConsentVerificationResult_Verified;
    else if (hr == WINBIO_E_CANCELED) result->ulVal = UserConsentVerificationResult_Canceled;
    else if (hr == WINBIO_E_CRED_PROV_SECURITY_LOCKOUT) result->ulVal = UserConsentVerificationResult_RetriesExhausted;
    else result->ulVal = availability_from_hresult( hr );
    return S_OK;
}

static HRESULT request_verification( IUnknown *invoker, HWND owner, HSTRING message,
                                     IAsyncOperation_UserConsentVerificationResult **result )
{
    struct consent_request *request;
    HRESULT hr;

    *result = NULL;
    if (!(request = calloc( 1, sizeof(*request) ))) return E_OUTOFMEMORY;
    request->IUnknown_iface.lpVtbl = &consent_request_vtbl;
    request->ref = 1;
    request->owner = owner;
    if (SUCCEEDED(hr = WindowsDuplicateString( message, &request->message )))
        hr = async_operation_user_consent_verification_result_create( invoker, &request->IUnknown_iface, request_verification_async, result );
    IUnknown_Release( &request->IUnknown_iface );
    return hr;
}

static HRESULT check_availability_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    if (!called_async) return STATUS_PENDING;

    result->vt = VT_UI4;
    result->ulVal = availability_from_hresult( WbioCheckConsent() );
    return S_OK;
}

static HRESULT WINAPI user_consent_verifier_statics_CheckAvailabilityAsync( IUserConsentVerifierStatics *iface, IAsyncOperation_UserConsentVerifierAvailability **result )
{
    TRACE( "iface %p, result %p\n", iface, result );
    return async_operation_user_consent_verifier_availability_create( (IUnknown *)iface, NULL, check_availability_async, result );
}

static HRESULT WINAPI user_consent_verifier_statics_RequestVerificationAsync( IUserConsentVerifierStatics *iface, HSTRING message,
    IAsyncOperation_UserConsentVerificationResult **result )
{
    TRACE( "iface %p, message %s, result %p\n", iface, debugstr_hstring( message ), result );
    return request_verification( (IUnknown *)iface, NULL, message, result );
}

static const struct IUserConsentVerifierStaticsVtbl user_consent_verifier_statics_vtbl =
{
    user_consent_verifier_statics_QueryInterface,
    user_consent_verifier_statics_AddRef,
    user_consent_verifier_statics_Release,
    /* IInspectable methods */
    user_consent_verifier_statics_GetIids,
    user_consent_verifier_statics_GetRuntimeClassName,
    user_consent_verifier_statics_GetTrustLevel,
    /* IUserConsentVerifierStatics methods */
    user_consent_verifier_statics_CheckAvailabilityAsync,
    user_consent_verifier_statics_RequestVerificationAsync,
};

DEFINE_IINSPECTABLE( user_consent_verifier_interop, IUserConsentVerifierInterop, struct user_consent_verifier_statics, IActivationFactory_iface )

static HRESULT WINAPI user_consent_verifier_interop_RequestVerificationForWindowAsync( IUserConsentVerifierInterop *iface, HWND window,
    HSTRING message, REFIID iid, void **operation )
{
    IAsyncOperation_UserConsentVerificationResult *result;
    HRESULT hr;

    TRACE( "iface %p, window %p, message %s, iid %s, operation %p\n", iface, window, debugstr_hstring( message ), debugstr_guid( iid ), operation );

    *operation = NULL;
    if (!IsWindow( window )) return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
    if (!IsEqualGUID( iid, &IID_IAsyncOperation_UserConsentVerificationResult ) && !IsEqualGUID( iid, &IID_IAsyncInfo ) &&
        !IsEqualGUID( iid, &IID_IInspectable ) && !IsEqualGUID( iid, &IID_IUnknown ))
        return E_NOINTERFACE;
    if (FAILED(hr = request_verification( (IUnknown *)iface, window, message, &result ))) return hr;
    hr = IAsyncOperation_UserConsentVerificationResult_QueryInterface( result, iid, operation );
    IAsyncOperation_UserConsentVerificationResult_Release( result );
    return hr;
}

static const struct IUserConsentVerifierInteropVtbl user_consent_verifier_interop_vtbl =
{
    user_consent_verifier_interop_QueryInterface,
    user_consent_verifier_interop_AddRef,
    user_consent_verifier_interop_Release,
    /* IInspectable methods */
    user_consent_verifier_interop_GetIids,
    user_consent_verifier_interop_GetRuntimeClassName,
    user_consent_verifier_interop_GetTrustLevel,
    /* IUserConsentVerifierInterop methods */
    user_consent_verifier_interop_RequestVerificationForWindowAsync,
};

static struct user_consent_verifier_statics user_consent_verifier_statics =
{
    {&factory_vtbl},
    {&user_consent_verifier_statics_vtbl},
    {&user_consent_verifier_interop_vtbl},
    1,
};

static IActivationFactory *user_consent_verifier_factory = &user_consent_verifier_statics.IActivationFactory_iface;

BOOL WINAPI DllMain( HINSTANCE instance, DWORD reason, void *reserved )
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        module = instance;
        DisableThreadLibraryCalls( instance );
    }
    return TRUE;
}

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    FIXME( "clsid %s, riid %s, out %p stub!\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *buffer = WindowsGetStringRawBuffer( classid, NULL );

    TRACE( "class %s, factory %p.\n", debugstr_hstring( classid ), factory );

    *factory = NULL;

    if (!wcscmp( buffer, RuntimeClass_Windows_Security_Credentials_UI_UserConsentVerifier ))
        IActivationFactory_QueryInterface( user_consent_verifier_factory, &IID_IActivationFactory, (void **)factory );

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}
