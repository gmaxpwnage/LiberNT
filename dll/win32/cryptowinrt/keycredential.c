/*
 * PROJECT:     LiberNT WinRT cryptography
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Keys that the user releases with a finger
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "private.h"
#include "bcrypt.h"
#include "winbio_err.h"
#include "publickey.h"
#include <libernt/libs/wbioclient/consent.h>

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(crypto);

C_ASSERT(PUBLIC_KEY_MODULUS_SIZE == WBIO_KEY_SIZE && PUBLIC_KEY_EXPONENT_SIZE == WBIO_EXPONENT_SIZE);

static HRESULT get_iids( const IID *iid, ULONG *iid_count, IID **iids )
{
    if (!(*iids = CoTaskMemAlloc( sizeof(IID) ))) return E_OUTOFMEMORY;
    **iids = *iid;
    *iid_count = 1;
    return S_OK;
}

static KeyCredentialStatus status_from_hresult( HRESULT hr )
{
    switch (hr)
    {
    case S_OK:
        return KeyCredentialStatus_Success;
    case WINBIO_E_CANCELED:
        return KeyCredentialStatus_UserCanceled;
    case WINBIO_E_CRED_PROV_SECURITY_LOCKOUT:
        return KeyCredentialStatus_SecurityDeviceLocked;
    case HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS):
        return KeyCredentialStatus_CredentialAlreadyExists;
    /* also what a program gets as long as the user has not set up a finger */
    case HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND):
    case HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND):
    case WINBIO_E_CRED_PROV_NO_CREDENTIAL:
    case WINBIO_E_CRED_PROV_DISABLED:
    case WINBIO_E_DISABLED:
    case WINBIO_E_SENSOR_UNAVAILABLE:
        return KeyCredentialStatus_NotFound;
    }
    return KeyCredentialStatus_UnknownError;
}

struct key_attestation
{
    IKeyCredentialAttestationResult IKeyCredentialAttestationResult_iface;
    LONG ref;
    IBuffer *chain;
    IBuffer *attestation;
    KeyCredentialAttestationStatus status;
};

static void key_attestation_destroy( struct key_attestation *impl )
{
    free( impl );
}

static inline struct key_attestation *impl_from_IKeyCredentialAttestationResult( IKeyCredentialAttestationResult *iface )
{
    return CONTAINING_RECORD( iface, struct key_attestation, IKeyCredentialAttestationResult_iface );
}

static HRESULT WINAPI key_attestation_QueryInterface( IKeyCredentialAttestationResult *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IKeyCredentialAttestationResult ))
    {
        IKeyCredentialAttestationResult_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI key_attestation_AddRef( IKeyCredentialAttestationResult *iface )
{
    return InterlockedIncrement( &impl_from_IKeyCredentialAttestationResult( iface )->ref );
}

static ULONG WINAPI key_attestation_Release( IKeyCredentialAttestationResult *iface )
{
    struct key_attestation *impl = impl_from_IKeyCredentialAttestationResult( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) key_attestation_destroy( impl );
    return ref;
}

static HRESULT WINAPI key_attestation_GetIids( IKeyCredentialAttestationResult *iface, ULONG *iid_count, IID **iids )
{
    return get_iids( &IID_IKeyCredentialAttestationResult, iid_count, iids );
}

static HRESULT WINAPI key_attestation_GetRuntimeClassName( IKeyCredentialAttestationResult *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_Security_Credentials_KeyCredentialAttestationResult, wcslen( RuntimeClass_Windows_Security_Credentials_KeyCredentialAttestationResult ), class_name );
}

static HRESULT WINAPI key_attestation_GetTrustLevel( IKeyCredentialAttestationResult *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI key_attestation_get_CertificateChainBuffer( IKeyCredentialAttestationResult *iface, IBuffer **value )
{
    struct key_attestation *impl = impl_from_IKeyCredentialAttestationResult( iface );

    if ((*value = impl->chain)) IBuffer_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI key_attestation_get_AttestationBuffer( IKeyCredentialAttestationResult *iface, IBuffer **value )
{
    struct key_attestation *impl = impl_from_IKeyCredentialAttestationResult( iface );

    if ((*value = impl->attestation)) IBuffer_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI key_attestation_get_Status( IKeyCredentialAttestationResult *iface, KeyCredentialAttestationStatus *value )
{
    *value = impl_from_IKeyCredentialAttestationResult( iface )->status;
    return S_OK;
}

static const struct IKeyCredentialAttestationResultVtbl key_attestation_vtbl =
{
    key_attestation_QueryInterface,
    key_attestation_AddRef,
    key_attestation_Release,
    key_attestation_GetIids,
    key_attestation_GetRuntimeClassName,
    key_attestation_GetTrustLevel,
    key_attestation_get_CertificateChainBuffer,
    key_attestation_get_AttestationBuffer,
    key_attestation_get_Status,
};

struct key_signature
{
    IKeyCredentialOperationResult IKeyCredentialOperationResult_iface;
    LONG ref;
    IBuffer *buffer;
    KeyCredentialStatus status;
};

static void key_signature_destroy( struct key_signature *impl )
{
    if (impl->buffer) IBuffer_Release( impl->buffer );
    free( impl );
}

static inline struct key_signature *impl_from_IKeyCredentialOperationResult( IKeyCredentialOperationResult *iface )
{
    return CONTAINING_RECORD( iface, struct key_signature, IKeyCredentialOperationResult_iface );
}

static HRESULT WINAPI key_signature_QueryInterface( IKeyCredentialOperationResult *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IKeyCredentialOperationResult ))
    {
        IKeyCredentialOperationResult_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI key_signature_AddRef( IKeyCredentialOperationResult *iface )
{
    return InterlockedIncrement( &impl_from_IKeyCredentialOperationResult( iface )->ref );
}

static ULONG WINAPI key_signature_Release( IKeyCredentialOperationResult *iface )
{
    struct key_signature *impl = impl_from_IKeyCredentialOperationResult( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) key_signature_destroy( impl );
    return ref;
}

static HRESULT WINAPI key_signature_GetIids( IKeyCredentialOperationResult *iface, ULONG *iid_count, IID **iids )
{
    return get_iids( &IID_IKeyCredentialOperationResult, iid_count, iids );
}

static HRESULT WINAPI key_signature_GetRuntimeClassName( IKeyCredentialOperationResult *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_Security_Credentials_KeyCredentialOperationResult, wcslen( RuntimeClass_Windows_Security_Credentials_KeyCredentialOperationResult ), class_name );
}

static HRESULT WINAPI key_signature_GetTrustLevel( IKeyCredentialOperationResult *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI key_signature_get_Result( IKeyCredentialOperationResult *iface, IBuffer **value )
{
    struct key_signature *impl = impl_from_IKeyCredentialOperationResult( iface );

    if ((*value = impl->buffer)) IBuffer_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI key_signature_get_Status( IKeyCredentialOperationResult *iface, KeyCredentialStatus *value )
{
    *value = impl_from_IKeyCredentialOperationResult( iface )->status;
    return S_OK;
}

static const struct IKeyCredentialOperationResultVtbl key_signature_vtbl =
{
    key_signature_QueryInterface,
    key_signature_AddRef,
    key_signature_Release,
    key_signature_GetIids,
    key_signature_GetRuntimeClassName,
    key_signature_GetTrustLevel,
    key_signature_get_Result,
    key_signature_get_Status,
};

struct key_retrieval
{
    IKeyCredentialRetrievalResult IKeyCredentialRetrievalResult_iface;
    LONG ref;
    IKeyCredential *credential;
    KeyCredentialStatus status;
};

static void key_retrieval_destroy( struct key_retrieval *impl )
{
    if (impl->credential) IKeyCredential_Release( impl->credential );
    free( impl );
}

static inline struct key_retrieval *impl_from_IKeyCredentialRetrievalResult( IKeyCredentialRetrievalResult *iface )
{
    return CONTAINING_RECORD( iface, struct key_retrieval, IKeyCredentialRetrievalResult_iface );
}

static HRESULT WINAPI key_retrieval_QueryInterface( IKeyCredentialRetrievalResult *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IKeyCredentialRetrievalResult ))
    {
        IKeyCredentialRetrievalResult_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI key_retrieval_AddRef( IKeyCredentialRetrievalResult *iface )
{
    return InterlockedIncrement( &impl_from_IKeyCredentialRetrievalResult( iface )->ref );
}

static ULONG WINAPI key_retrieval_Release( IKeyCredentialRetrievalResult *iface )
{
    struct key_retrieval *impl = impl_from_IKeyCredentialRetrievalResult( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) key_retrieval_destroy( impl );
    return ref;
}

static HRESULT WINAPI key_retrieval_GetIids( IKeyCredentialRetrievalResult *iface, ULONG *iid_count, IID **iids )
{
    return get_iids( &IID_IKeyCredentialRetrievalResult, iid_count, iids );
}

static HRESULT WINAPI key_retrieval_GetRuntimeClassName( IKeyCredentialRetrievalResult *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_Security_Credentials_KeyCredentialRetrievalResult, wcslen( RuntimeClass_Windows_Security_Credentials_KeyCredentialRetrievalResult ), class_name );
}

static HRESULT WINAPI key_retrieval_GetTrustLevel( IKeyCredentialRetrievalResult *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI key_retrieval_get_Credential( IKeyCredentialRetrievalResult *iface, IKeyCredential **value )
{
    struct key_retrieval *impl = impl_from_IKeyCredentialRetrievalResult( iface );

    if ((*value = impl->credential)) IKeyCredential_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI key_retrieval_get_Status( IKeyCredentialRetrievalResult *iface, KeyCredentialStatus *value )
{
    *value = impl_from_IKeyCredentialRetrievalResult( iface )->status;
    return S_OK;
}

static const struct IKeyCredentialRetrievalResultVtbl key_retrieval_vtbl =
{
    key_retrieval_QueryInterface,
    key_retrieval_AddRef,
    key_retrieval_Release,
    key_retrieval_GetIids,
    key_retrieval_GetRuntimeClassName,
    key_retrieval_GetTrustLevel,
    key_retrieval_get_Credential,
    key_retrieval_get_Status,
};

struct key_credential
{
    IKeyCredential IKeyCredential_iface;
    LONG ref;
    HSTRING name;
    UCHAR modulus[WBIO_KEY_SIZE];
    UCHAR exponent[WBIO_EXPONENT_SIZE];
};

static void key_credential_destroy( struct key_credential *impl )
{
    WindowsDeleteString( impl->name );
    free( impl );
}

/* What there is to sign, for the thread that asks the user */
struct sign_request
{
    IUnknown IUnknown_iface;
    LONG ref;
    HSTRING name;
    UCHAR digest[WBIO_DIGEST_SIZE];
};

static HRESULT WINAPI sign_request_QueryInterface( IUnknown *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown )) return E_NOINTERFACE;
    IUnknown_AddRef( iface );
    *out = iface;
    return S_OK;
}

static ULONG WINAPI sign_request_AddRef( IUnknown *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct sign_request, IUnknown_iface )->ref );
}

static ULONG WINAPI sign_request_Release( IUnknown *iface )
{
    struct sign_request *impl = CONTAINING_RECORD( iface, struct sign_request, IUnknown_iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->name );
        free( impl );
    }
    return ref;
}

static const struct IUnknownVtbl sign_request_vtbl =
{
    sign_request_QueryInterface,
    sign_request_AddRef,
    sign_request_Release,
};

static HRESULT sign_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct sign_request *request = CONTAINING_RECORD( param, struct sign_request, IUnknown_iface );
    UCHAR signature[WBIO_KEY_SIZE];
    struct key_signature *impl;
    WBIO_SESSION session;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IKeyCredentialOperationResult_iface.lpVtbl = &key_signature_vtbl;
    impl->ref = 1;

    hr = WbioAskConsent( crypto_module, NULL, NULL, &session );
    if (SUCCEEDED(hr))
    {
        WBIO_CALL( hr, WbioSign( session, (WCHAR *)WindowsGetStringRawBuffer( request->name, NULL ), request->digest, signature ) );
        WbioEndConsent( &session );
    }
    if (SUCCEEDED(hr)) hr = buffer_create( signature, sizeof(signature), &impl->buffer );
    impl->status = status_from_hresult( hr );
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)&impl->IKeyCredentialOperationResult_iface;
    return S_OK;
}

static HRESULT attestation_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct key_attestation *impl;

    if (!called_async) return STATUS_PENDING;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IKeyCredentialAttestationResult_iface.lpVtbl = &key_attestation_vtbl;
    impl->ref = 1;
    impl->status = KeyCredentialAttestationStatus_NotSupported;
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)&impl->IKeyCredentialAttestationResult_iface;
    return S_OK;
}

static inline struct key_credential *impl_from_IKeyCredential( IKeyCredential *iface )
{
    return CONTAINING_RECORD( iface, struct key_credential, IKeyCredential_iface );
}

static HRESULT WINAPI key_credential_QueryInterface( IKeyCredential *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IKeyCredential ))
    {
        IKeyCredential_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI key_credential_AddRef( IKeyCredential *iface )
{
    return InterlockedIncrement( &impl_from_IKeyCredential( iface )->ref );
}

static ULONG WINAPI key_credential_Release( IKeyCredential *iface )
{
    struct key_credential *impl = impl_from_IKeyCredential( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) key_credential_destroy( impl );
    return ref;
}

static HRESULT WINAPI key_credential_GetIids( IKeyCredential *iface, ULONG *iid_count, IID **iids )
{
    return get_iids( &IID_IKeyCredential, iid_count, iids );
}

static HRESULT WINAPI key_credential_GetRuntimeClassName( IKeyCredential *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_Security_Credentials_KeyCredential, wcslen( RuntimeClass_Windows_Security_Credentials_KeyCredential ), class_name );
}

static HRESULT WINAPI key_credential_GetTrustLevel( IKeyCredential *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI key_credential_get_Name( IKeyCredential *iface, HSTRING *value )
{
    return WindowsDuplicateString( impl_from_IKeyCredential( iface )->name, value );
}

static HRESULT WINAPI key_credential_RetrievePublicKeyWithBlobType( IKeyCredential *iface, CryptographicPublicKeyBlobType type,
                                                                    IBuffer **value )
{
    struct key_credential *impl = impl_from_IKeyCredential( iface );
    UCHAR blob[PUBLIC_KEY_LIMIT];
    ULONG size;

    *value = NULL;
    if (!(size = EncodePublicKey( type, impl->modulus, impl->exponent, blob ))) return E_INVALIDARG;
    return buffer_create( blob, size, value );
}

static HRESULT WINAPI key_credential_RetrievePublicKeyWithDefaultBlobType( IKeyCredential *iface, IBuffer **value )
{
    return key_credential_RetrievePublicKeyWithBlobType( iface, CryptographicPublicKeyBlobType_X509SubjectPublicKeyInfo, value );
}

static HRESULT WINAPI key_credential_RequestSignAsync( IKeyCredential *iface, IBuffer *data,
                                                       IAsyncOperation_KeyCredentialOperationResult **value )
{
    struct key_credential *impl = impl_from_IKeyCredential( iface );
    struct sign_request *request;
    UINT32 size;
    BYTE *bytes;
    HRESULT hr;

    TRACE( "iface %p, data %p, value %p.\n", iface, data, value );

    *value = NULL;
    if (FAILED(hr = buffer_get_data( data, &bytes, &size ))) return hr;
    if (!(request = calloc( 1, sizeof(*request) ))) return E_OUTOFMEMORY;
    request->IUnknown_iface.lpVtbl = &sign_request_vtbl;
    request->ref = 1;
    if (BCryptHash( BCRYPT_SHA256_ALG_HANDLE, NULL, 0, bytes, size, request->digest, sizeof(request->digest) )) hr = E_FAIL;
    if (SUCCEEDED(hr)) hr = WindowsDuplicateString( impl->name, &request->name );
    if (SUCCEEDED(hr))
        hr = async_operation_inspectable_create( &IID_IAsyncOperation_KeyCredentialOperationResult,
                L"Windows.Foundation.IAsyncOperation`1<Windows.Security.Credentials.KeyCredentialOperationResult>",
                (IUnknown *)iface, &request->IUnknown_iface, sign_async, (IAsyncOperation_IInspectable **)value );
    IUnknown_Release( &request->IUnknown_iface );
    return hr;
}

static HRESULT WINAPI key_credential_GetAttestationAsync( IKeyCredential *iface,
                                                          IAsyncOperation_KeyCredentialAttestationResult **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return async_operation_inspectable_create( &IID_IAsyncOperation_KeyCredentialAttestationResult,
            L"Windows.Foundation.IAsyncOperation`1<Windows.Security.Credentials.KeyCredentialAttestationResult>",
            (IUnknown *)iface, NULL, attestation_async, (IAsyncOperation_IInspectable **)value );
}

static const struct IKeyCredentialVtbl key_credential_vtbl =
{
    key_credential_QueryInterface,
    key_credential_AddRef,
    key_credential_Release,
    key_credential_GetIids,
    key_credential_GetRuntimeClassName,
    key_credential_GetTrustLevel,
    key_credential_get_Name,
    key_credential_RetrievePublicKeyWithDefaultBlobType,
    key_credential_RetrievePublicKeyWithBlobType,
    key_credential_RequestSignAsync,
    key_credential_GetAttestationAsync,
};

/* Without an option the key is opened, which does not take a finger */
HRESULT key_retrieval_run( HSTRING name, const KeyCredentialCreationOption *option, PROPVARIANT *result )
{
    WCHAR *text = (WCHAR *)WindowsGetStringRawBuffer( name, NULL );
    struct key_credential *credential;
    struct key_retrieval *impl;
    RPC_BINDING_HANDLE binding;
    WBIO_SESSION session;
    HRESULT hr;

    credential = calloc( 1, sizeof(*credential) );
    impl = calloc( 1, sizeof(*impl) );
    if (!credential || !impl || FAILED(WindowsDuplicateString( name, &credential->name )))
    {
        free( credential );
        free( impl );
        return E_OUTOFMEMORY;
    }
    credential->IKeyCredential_iface.lpVtbl = &key_credential_vtbl;
    credential->ref = 1;
    impl->IKeyCredentialRetrievalResult_iface.lpVtbl = &key_retrieval_vtbl;
    impl->ref = 1;

    hr = WbioCheckConsent();
    if (SUCCEEDED(hr) && (!option || *option == KeyCredentialCreationOption_FailIfExists))
    {
        if (SUCCEEDED(hr = WbioConnect( &binding )))
        {
            WBIO_CALL( hr, WbioOpenKey( binding, text, credential->modulus, credential->exponent ) );
            RpcBindingFree( &binding );
        }
        if (option)
        {
            if (SUCCEEDED(hr)) hr = HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            else if (status_from_hresult( hr ) == KeyCredentialStatus_NotFound) hr = S_OK;
        }
    }
    if (SUCCEEDED(hr) && option && SUCCEEDED(hr = WbioAskConsent( crypto_module, NULL, NULL, &session )))
    {
        WBIO_CALL( hr, WbioCreateKey( session, text, *option == KeyCredentialCreationOption_ReplaceExisting,
                                      credential->modulus, credential->exponent ) );
        WbioEndConsent( &session );
    }
    impl->status = status_from_hresult( hr );
    if (SUCCEEDED(hr)) impl->credential = &credential->IKeyCredential_iface;
    else IKeyCredential_Release( &credential->IKeyCredential_iface );
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)&impl->IKeyCredentialRetrievalResult_iface;
    return S_OK;
}

BOOL key_credentials_supported(void)
{
    return SUCCEEDED(WbioCheckConsent());
}

HRESULT key_delete( HSTRING name )
{
    RPC_BINDING_HANDLE binding;
    HRESULT hr;

    if (FAILED(hr = WbioConnect( &binding ))) return hr;
    WBIO_CALL( hr, WbioDeleteKey( binding, (WCHAR *)WindowsGetStringRawBuffer( name, NULL ) ) );
    RpcBindingFree( &binding );
    return hr;
}
