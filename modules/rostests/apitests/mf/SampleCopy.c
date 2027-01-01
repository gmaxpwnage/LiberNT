/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test IMFSample::CopyToBuffer between Direct3D 11 textures
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#define COBJMACROS
#include <apitest.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>

#define WIDTH 128
#define HEIGHT 64
#define SLICES 3
#define MAX_ROWS (HEIGHT * 2)
#define MAX_PITCH (WIDTH * 4)

static BYTE Pattern[SLICES][MAX_ROWS * MAX_PITCH];

static BYTE Expected(UINT Slice, UINT Offset)
{
    return (BYTE)(Offset * 7 + Offset / 251 + Slice * 85 + 1);
}

static IMFMediaBuffer *CreateBuffer(ID3D11Device *Device, DXGI_FORMAT Format, UINT Slices, UINT Slice, BOOL Filled)
{
    D3D11_SUBRESOURCE_DATA Data[SLICES];
    D3D11_TEXTURE2D_DESC Desc = { WIDTH, HEIGHT, 1, Slices, Format, { 1, 0 }, D3D11_USAGE_DEFAULT,
                                  D3D11_BIND_SHADER_RESOURCE, 0, 0 };
    UINT Pitch = Format == DXGI_FORMAT_NV12 ? WIDTH : WIDTH * 4, i;
    IMFMediaBuffer *Buffer = NULL;
    ID3D11Texture2D *Texture;
    HRESULT Hr;

    for (i = 0; i < Slices; i++)
    {
        Data[i].pSysMem = Pattern[i];
        Data[i].SysMemPitch = Pitch;
        Data[i].SysMemSlicePitch = 0;
    }
    Hr = ID3D11Device_CreateTexture2D(Device, &Desc, Filled ? Data : NULL, &Texture);
    ok(Hr == S_OK, "Format %u: CreateTexture2D: %#lx\n", Format, Hr);
    if (FAILED(Hr)) return NULL;
    Hr = MFCreateDXGISurfaceBuffer(&IID_ID3D11Texture2D, (IUnknown *)Texture, Slice, FALSE, &Buffer);
    ok(Hr == S_OK, "Format %u: MFCreateDXGISurfaceBuffer: %#lx\n", Format, Hr);
    ID3D11Texture2D_Release(Texture);
    return Buffer;
}

static void CheckBuffer(const char *Name, IMFMediaBuffer *Buffer, UINT Slice, UINT Size, BYTE Changed)
{
    DWORD Maximum = 0, Length = 0, i, Wrong = 0;
    BYTE *Data;
    HRESULT Hr;

    Hr = IMFMediaBuffer_GetCurrentLength(Buffer, &Length);
    ok(Hr == S_OK, "%s: GetCurrentLength: %#lx\n", Name, Hr);
    ok(Length == Size, "%s: %lu bytes instead of %u\n", Name, Length, Size);
    Hr = IMFMediaBuffer_Lock(Buffer, &Data, &Maximum, &Length);
    ok(Hr == S_OK, "%s: Lock: %#lx\n", Name, Hr);
    if (FAILED(Hr)) return;
    ok(Length == Size, "%s: locked %lu bytes instead of %u\n", Name, Length, Size);
    for (i = 0; i < min(Length, Size); i++)
        if (Data[i] != (BYTE)(Expected(Slice, i) ^ Changed)) Wrong++;
    ok(Wrong == 0, "%s: %lu wrong bytes\n", Name, Wrong);
    IMFMediaBuffer_Unlock(Buffer);
}

static void TestFormat(ID3D11Device *Device, ID3D11Device *Other, DXGI_FORMAT Format, UINT Size)
{
    IMFMediaBuffer *Source, *Target, *Foreign;
    DWORD Maximum, Length, i;
    IMFSample *Sample;
    UINT Support = 0;
    BYTE *Data;
    HRESULT Hr;

    Hr = ID3D11Device_CheckFormatSupport(Device, Format, &Support);
    if (FAILED(Hr) || !(Support & D3D11_FORMAT_SUPPORT_TEXTURE2D))
    {
        skip("Format %u is not supported\n", Format);
        return;
    }
    Source = CreateBuffer(Device, Format, SLICES, 1, TRUE);
    Target = CreateBuffer(Device, Format, 1, 0, FALSE);
    Foreign = Other ? CreateBuffer(Other, Format, 1, 0, FALSE) : NULL;
    Hr = MFCreateSample(&Sample);
    ok(Hr == S_OK, "MFCreateSample: %#lx\n", Hr);
    if (Source && Target && SUCCEEDED(Hr))
    {
        IMFMediaBuffer_SetCurrentLength(Source, Size);
        Hr = IMFSample_AddBuffer(Sample, Source);
        ok(Hr == S_OK, "AddBuffer: %#lx\n", Hr);
        Hr = IMFSample_CopyToBuffer(Sample, Target);
        ok(Hr == S_OK, "Format %u: CopyToBuffer: %#lx\n", Format, Hr);
        CheckBuffer("One device", Target, 1, Size, 0);
        CheckBuffer("The source", Source, 1, Size, 0);

        /* What the processor wrote before has to arrive as well */
        Hr = IMFMediaBuffer_Lock(Source, &Data, &Maximum, &Length);
        ok(Hr == S_OK, "Format %u: Lock: %#lx\n", Format, Hr);
        if (SUCCEEDED(Hr))
        {
            for (i = 0; i < Length; i++) Data[i] ^= 0xff;
            IMFMediaBuffer_Unlock(Source);
            Hr = IMFSample_CopyToBuffer(Sample, Target);
            ok(Hr == S_OK, "Format %u: CopyToBuffer: %#lx\n", Format, Hr);
            CheckBuffer("After a change", Target, 1, Size, 0xff);
        }
        if (Foreign)
        {
            Hr = IMFSample_CopyToBuffer(Sample, Foreign);
            ok(Hr == S_OK, "Format %u: CopyToBuffer to another device: %#lx\n", Format, Hr);
            CheckBuffer("Another device", Foreign, 1, Size, 0xff);
        }
    }
    if (Sample) IMFSample_Release(Sample);
    if (Foreign) IMFMediaBuffer_Release(Foreign);
    if (Target) IMFMediaBuffer_Release(Target);
    if (Source) IMFMediaBuffer_Release(Source);
}

START_TEST(SampleCopy)
{
    ID3D11Device *Device = NULL, *Other = NULL;
    UINT Slice, i;
    HRESULT Hr;

    for (Slice = 0; Slice < SLICES; Slice++)
        for (i = 0; i < sizeof(Pattern[0]); i++) Pattern[Slice][i] = Expected(Slice, i);

    Hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    ok(Hr == S_OK, "MFStartup: %#lx\n", Hr);
    if (FAILED(Hr)) return;
    Hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Device, NULL, NULL);
    if (FAILED(Hr))
        Hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Device, NULL, NULL);
    if (FAILED(Hr))
    {
        skip("No Direct3D 11 device: %#lx\n", Hr);
        MFShutdown();
        return;
    }
    Hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Other, NULL, NULL);
    if (FAILED(Hr)) Other = NULL;
    TestFormat(Device, Other, DXGI_FORMAT_NV12, WIDTH * HEIGHT * 3 / 2);
    TestFormat(Device, Other, DXGI_FORMAT_B8G8R8A8_UNORM, WIDTH * HEIGHT * 4);
    if (Other) ID3D11Device_Release(Other);
    ID3D11Device_Release(Device);
    MFShutdown();
}
