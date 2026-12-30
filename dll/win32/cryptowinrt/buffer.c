/*
 * PROJECT:     LiberNT WinRT cryptography
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Buffers of the runtime
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "private.h"
#include "roapi.h"
#include "robuffer.h"

HRESULT buffer_get_data( IBuffer *buffer, BYTE **data, UINT32 *size )
{
    IBufferByteAccess *access;
    HRESULT hr;

    *data = NULL;
    *size = 0;
    if (!buffer) return E_POINTER;
    if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access ))) return hr;
    if (SUCCEEDED(hr = IBufferByteAccess_Buffer( access, data ))) hr = IBuffer_get_Length( buffer, size );
    IBufferByteAccess_Release( access );
    return hr;
}

HRESULT buffer_create( const void *data, UINT32 size, IBuffer **out )
{
    static const WCHAR name[] = L"Windows.Storage.Streams.Buffer";
    IBufferFactory *factory;
    HSTRING_HEADER header;
    UINT32 length;
    HSTRING str;
    BYTE *bytes;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = WindowsCreateStringReference( name, ARRAY_SIZE(name) - 1, &header, &str ))) return hr;
    if (FAILED(hr = RoGetActivationFactory( str, &IID_IBufferFactory, (void **)&factory ))) return hr;
    hr = IBufferFactory_Create( factory, size, out );
    IBufferFactory_Release( factory );
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(hr = buffer_get_data( *out, &bytes, &length )))
    {
        if (data) memcpy( bytes, data, size );
        hr = IBuffer_put_Length( *out, size );
    }
    if (FAILED(hr))
    {
        IBuffer_Release( *out );
        *out = NULL;
    }
    return hr;
}
