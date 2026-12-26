/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests that a new pixel shader never draws what a destroyed one did
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <stdio.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wine/test.h>

#define DROP(p) do { if (p) { (p)->Release(); (p) = NULL; } } while (0)
#define SIZE 8
#define ROUNDS 100

static ID3D11Device *Device;
static ID3D11DeviceContext *Context;

static ID3D11Texture2D *MakeTexture(UINT Samples, D3D11_USAGE Usage, UINT Bind, UINT Access)
{
    const D3D11_TEXTURE2D_DESC Desc = { SIZE, SIZE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, { Samples, 0 }, Usage, Bind, Access, 0 };
    ID3D11Texture2D *Texture = NULL;

    Device->CreateTexture2D(&Desc, NULL, &Texture);
    ok(!!Texture, "no texture with %u samples\n", Samples);
    return Texture;
}

static ID3DBlob *Compile(const char *Source, const char *Target)
{
    ID3DBlob *Code = NULL, *Messages = NULL;
    HRESULT Hr = D3DCompile(Source, strlen(Source), NULL, NULL, NULL, "main", Target, 0, 0, &Code, &Messages);

    ok(Hr == S_OK, "%s: %#lx %s\n", Target, Hr, Messages ? (const char *)Messages->GetBufferPointer() : "");
    DROP(Messages);
    return Code;
}

static UINT ReadTexel(ID3D11Texture2D *Texture)
{
    D3D11_MAPPED_SUBRESOURCE Map;
    UINT Value = 0xdeadbeef;

    if (Context->Map(Texture, 0, D3D11_MAP_READ, 0, &Map) == S_OK)
    {
        Value = *(const UINT *)Map.pData;
        Context->Unmap(Texture, 0);
    }
    return Value;
}

START_TEST(shader_reuse)
{
    static const D3D_FEATURE_LEVEL Level = D3D_FEATURE_LEVEL_11_0;
    static const D3D11_VIEWPORT Viewport = { 0, 0, SIZE, SIZE, 0, 1 };
    ID3D11Texture2D *Targets[2], *Resolved, *Readback[2];
    ID3D11RenderTargetView *Views[2] = { NULL, NULL };
    ID3D11VertexShader *Vertex = NULL;
    UINT Wrong[2] = { 0, 0 };
    ID3DBlob *Code;
    char Source[160];
    HRESULT Hr;

    Hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &Level, 1, D3D11_SDK_VERSION, &Device, NULL, &Context);
    if (FAILED(Hr))
    {
        skip("no device: %#lx\n", Hr);
        return;
    }

    Code = Compile("float4 main(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0, 1); }", "vs_4_0");
    if (Code)
        Device->CreateVertexShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Vertex);
    ok(!!Vertex, "no vertex shader\n");
    DROP(Code);

    for (UINT i = 0; i < 2; ++i)
    {
        Targets[i] = MakeTexture(i ? 4 : 1, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0);
        Readback[i] = MakeTexture(1, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ);
        if (Targets[i])
            Device->CreateRenderTargetView(Targets[i], NULL, &Views[i]);
    }
    Resolved = MakeTexture(1, D3D11_USAGE_DEFAULT, 0, 0);
    if (!Vertex || !Views[0] || !Views[1] || !Readback[0] || !Readback[1] || !Resolved)
        goto Done;

    Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Context->VSSetShader(Vertex, NULL, 0);
    Context->RSSetViewports(1, &Viewport);

    for (UINT Round = 0; Round < ROUNDS; ++Round)
    {
        const UINT Want = 0xff000000 | (Round + 1) | (255 - Round) << 8;
        ID3D11PixelShader *Pixel = NULL;

        sprintf(Source, "float4 main() : SV_Target { return float4(%u / 255.0, %u / 255.0, 0, 1); }", Round + 1, 255 - Round);
        Code = Compile(Source, "ps_4_0");
        if (Code)
            Device->CreatePixelShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Pixel);
        DROP(Code);
        if (!Pixel)
        {
            ok(0, "Round %u: no pixel shader\n", Round);
            break;
        }

        /* The device destroys the last shader here */
        Context->PSSetShader(Pixel, NULL, 0);
        DROP(Pixel);

        for (UINT i = 0; i < 2; ++i)
        {
            Context->OMSetRenderTargets(1, &Views[(Round + i) % 2], NULL);
            Context->Draw(3, 0);
        }
        Context->ResolveSubresource(Resolved, 0, Targets[1], 0, DXGI_FORMAT_R8G8B8A8_UNORM);
        Context->CopyResource(Readback[0], Targets[0]);
        Context->CopyResource(Readback[1], Resolved);

        for (UINT i = 0; i < 2; ++i)
        {
            const UINT Got = ReadTexel(Readback[i]);
            if (Got != Want && !Wrong[i]++)
                trace("Round %u, %u samples: got %08x, expected %08x\n", Round, i ? 4 : 1, Got, Want);
        }
    }
    ok(!Wrong[0], "%u of %u shaders drew a wrong color\n", Wrong[0], ROUNDS);
    ok(!Wrong[1], "%u of %u shaders drew a wrong color with 4 samples\n", Wrong[1], ROUNDS);

Done:
    DROP(Resolved);
    for (UINT i = 0; i < 2; ++i)
    {
        DROP(Views[i]);
        DROP(Targets[i]);
        DROP(Readback[i]);
    }
    DROP(Vertex);
    DROP(Context);
    DROP(Device);
}
