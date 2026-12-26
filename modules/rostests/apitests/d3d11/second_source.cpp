/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests blending with the second output of the pixel shader after draws to other targets
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <stdio.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wine/test.h>

#define DROP(p) do { if (p) { (p)->Release(); (p) = NULL; } } while (0)
#define SIZE 16

enum { FLOATS, UINTS, SINTS, KINDS };
static const char *const Types[KINDS] = { "float4", "uint4", "int4" };

/* What was bound as the second target before the blending */
static const struct
{
    const char *Name;
    DXGI_FORMAT Format;
    UINT Kind;
} Seconds[] =
{
    { "nothing", DXGI_FORMAT_UNKNOWN, FLOATS },
    { "B8G8R8A8_UNORM", DXGI_FORMAT_B8G8R8A8_UNORM, FLOATS },
    { "R8G8B8A8_SRGB", DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, FLOATS },
    { "R8G8B8A8_SNORM", DXGI_FORMAT_R8G8B8A8_SNORM, FLOATS },
    { "R8_UNORM", DXGI_FORMAT_R8_UNORM, FLOATS },
    { "R16G16_FLOAT", DXGI_FORMAT_R16G16_FLOAT, FLOATS },
    { "R11G11B10_FLOAT", DXGI_FORMAT_R11G11B10_FLOAT, FLOATS },
    { "R32G32B32A32_FLOAT", DXGI_FORMAT_R32G32B32A32_FLOAT, FLOATS },
    { "R8G8B8A8_UINT", DXGI_FORMAT_R8G8B8A8_UINT, UINTS },
    { "R32_UINT", DXGI_FORMAT_R32_UINT, UINTS },
    { "R16G16B16A16_SINT", DXGI_FORMAT_R16G16B16A16_SINT, SINTS },
    { "R8_SINT", DXGI_FORMAT_R8_SINT, SINTS },
};

static const struct
{
    const char *Name;
    D3D11_BLEND Factor;
} Factors[] =
{
    { "SRC1_COLOR", D3D11_BLEND_SRC1_COLOR },
    { "INV_SRC1_COLOR", D3D11_BLEND_INV_SRC1_COLOR },
    { "SRC1_ALPHA", D3D11_BLEND_SRC1_ALPHA },
    { "INV_SRC1_ALPHA", D3D11_BLEND_INV_SRC1_ALPHA },
};

static const float Pairs[][2][4] =
{
    { { 0.0f, 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } },
    { { 0.25f, 0.0f, 0.125f, 0.5f }, { 0.0f, 0.0f, 0.0f, 0.0f } },
    { { 0.0f, 0.25f, 0.0f, 0.25f }, { 0.25f, 0.5f, 0.75f, 0.5f } },
};

static const char Source[] =
    "cbuffer Values : register(b0) { float4 First, Second; };\n"
    "float4 Whole(uint Id : SV_VertexID) : SV_Position\n"
    "{\n"
    "    return float4(Id == 1 ? 3 : -1, Id == 2 ? -3 : 1, 0, 1);\n"
    "}\n"
    "void Two(out float4 A : SV_Target0, out TYPE B : SV_Target1)\n"
    "{\n"
    "    A = First; B = TYPE(Second);\n"
    "}\n";

static ID3D11Device *Device;
static ID3D11DeviceContext *Context;

static ID3DBlob *Compile(const char *Entry, const char *Target, UINT Kind)
{
    const D3D_SHADER_MACRO Macros[] = { { "TYPE", Types[Kind] }, { NULL, NULL } };
    ID3DBlob *Code = NULL, *Messages = NULL;
    HRESULT Hr;

    Hr = D3DCompile(Source, sizeof(Source) - 1, NULL, Macros, NULL, Entry, Target, 0, 0, &Code, &Messages);
    ok(Hr == S_OK, "%s %s: %#lx %s\n", Entry, Types[Kind], Hr, Messages ? (const char *)Messages->GetBufferPointer() : "");
    DROP(Messages);
    return Code;
}

static ID3D11Texture2D *MakeTexture(DXGI_FORMAT Format, BOOL Staging)
{
    const D3D11_TEXTURE2D_DESC Desc = { SIZE, SIZE, 1, 1, Format, { 1, 0 }, Staging ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT,
                                        Staging ? 0u : (UINT)D3D11_BIND_RENDER_TARGET, Staging ? (UINT)D3D11_CPU_ACCESS_READ : 0u };
    ID3D11Texture2D *Texture = NULL;

    Device->CreateTexture2D(&Desc, NULL, &Texture);
    ok(!!Texture, "no texture of format %u\n", Format);
    return Texture;
}

static float Apply(D3D11_BLEND Factor, const float *Second, UINT Channel)
{
    switch (Factor)
    {
        case D3D11_BLEND_SRC1_COLOR: return Second[Channel];
        case D3D11_BLEND_INV_SRC1_COLOR: return 1.0f - Second[Channel];
        case D3D11_BLEND_SRC1_ALPHA: return Second[3];
        default: return 1.0f - Second[3];
    }
}

static D3D11_BLEND AlphaFactor(D3D11_BLEND Factor)
{
    if (Factor == D3D11_BLEND_SRC1_COLOR)
        return D3D11_BLEND_SRC1_ALPHA;
    return Factor == D3D11_BLEND_INV_SRC1_COLOR ? D3D11_BLEND_INV_SRC1_ALPHA : Factor;
}

static void Check(ID3D11Texture2D *Target, ID3D11Texture2D *Staging, const float *Base, UINT Pair, UINT Factor, const char *Before)
{
    D3D11_MAPPED_SUBRESOURCE Map = {};

    Context->CopyResource(Staging, Target);
    if (FAILED(Context->Map(Staging, 0, D3D11_MAP_READ, 0, &Map)))
    {
        ok(FALSE, "%s: the target cannot be read\n", Before);
        return;
    }
    const BYTE *Texel = (const BYTE *)Map.pData + SIZE / 2 * Map.RowPitch + SIZE / 2 * 4;
    for (UINT Channel = 0; Channel < 4; Channel++)
    {
        const float Sum = Pairs[Pair][0][Channel] + Base[Channel] * Apply(Factors[Factor].Factor, Pairs[Pair][1], Channel);
        const int Expected = (int)((Sum > 1.0f ? 1.0f : Sum) * 255.0f + 0.5f);

        ok(abs(Texel[Channel] - Expected) <= 1, "after %s, %s, pair %u, channel %u: %u, expected %d\n", Before,
           Factors[Factor].Name, Pair, Channel, Texel[Channel], Expected);
    }
    Context->Unmap(Staging, 0);
}

START_TEST(second_source)
{
    static const float Base[4] = { 1.0f, 0.5f, 0.25f, 0.75f };
    const D3D11_VIEWPORT Viewport = { 0, 0, SIZE, SIZE, 0, 1 };
    const D3D11_BUFFER_DESC ConstantDesc = { sizeof(Pairs[0]), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER };
    ID3D11BlendState *Blends[ARRAYSIZE(Factors)] = {};
    ID3D11PixelShader *Pixel[KINDS] = {};
    ID3D11VertexShader *Vertex = NULL;
    ID3D11RenderTargetView *View = NULL;
    ID3D11Texture2D *Target, *Staging;
    ID3D11Buffer *Constants = NULL;
    ID3DBlob *Code;

    if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Device, NULL, &Context)))
    {
        skip("no hardware device\n");
        return;
    }
    if ((Code = Compile("Whole", "vs_4_0", FLOATS)))
        Device->CreateVertexShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Vertex);
    DROP(Code);
    for (UINT Kind = 0; Kind < KINDS; Kind++)
    {
        if ((Code = Compile("Two", "ps_4_0", Kind)))
            Device->CreatePixelShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Pixel[Kind]);
        DROP(Code);
        ok(!!Pixel[Kind], "no pixel shader %u\n", Kind);
    }
    for (UINT Factor = 0; Factor < ARRAYSIZE(Factors); Factor++)
    {
        const D3D11_BLEND Dest = Factors[Factor].Factor;
        const D3D11_BLEND_DESC Desc = { FALSE, FALSE, { { TRUE, D3D11_BLEND_ONE, Dest, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE,
                                        AlphaFactor(Dest), D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL } } };

        Device->CreateBlendState(&Desc, &Blends[Factor]);
        ok(!!Blends[Factor], "no blend state %u\n", Factor);
    }
    Device->CreateBuffer(&ConstantDesc, NULL, &Constants);
    Target = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, FALSE);
    Staging = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, TRUE);
    if (Target)
        Device->CreateRenderTargetView(Target, NULL, &View);
    ok(View && Vertex && Constants, "something is missing\n");

    if (View && Staging)
    {
        Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        Context->VSSetShader(Vertex, NULL, 0);
        Context->PSSetConstantBuffers(0, 1, &Constants);
        Context->RSSetViewports(1, &Viewport);
        for (UINT Second = 0; Second < ARRAYSIZE(Seconds); Second++)
        {
            ID3D11Texture2D *Other = NULL;
            ID3D11RenderTargetView *OtherView = NULL;

            if (Seconds[Second].Format != DXGI_FORMAT_UNKNOWN && (Other = MakeTexture(Seconds[Second].Format, FALSE)))
                Device->CreateRenderTargetView(Other, NULL, &OtherView);
            for (UINT Pair = 0; Pair < ARRAYSIZE(Pairs); Pair++)
            {
                for (UINT Factor = 0; Factor < ARRAYSIZE(Factors); Factor++)
                {
                    ID3D11RenderTargetView *const Views[2] = { View, OtherView };

                    Context->UpdateSubresource(Constants, 0, NULL, Pairs[Pair], 0, 0);
                    if (OtherView)
                    {
                        Context->OMSetBlendState(NULL, NULL, ~0u);
                        Context->OMSetRenderTargets(2, Views, NULL);
                        Context->PSSetShader(Pixel[Seconds[Second].Kind], NULL, 0);
                        Context->Draw(3, 0);
                        Context->Flush();
                    }
                    Context->OMSetRenderTargets(1, &View, NULL);
                    Context->ClearRenderTargetView(View, Base);
                    Context->OMSetBlendState(Blends[Factor], NULL, ~0u);
                    Context->PSSetShader(Pixel[FLOATS], NULL, 0);
                    Context->Draw(3, 0);
                    Check(Target, Staging, Base, Pair, Factor, Seconds[Second].Name);
                }
            }
            DROP(OtherView);
            DROP(Other);
        }
    }

    Context->ClearState();
    DROP(View);
    DROP(Target);
    DROP(Staging);
    DROP(Constants);
    DROP(Vertex);
    for (UINT Kind = 0; Kind < KINDS; Kind++)
        DROP(Pixel[Kind]);
    for (UINT Factor = 0; Factor < ARRAYSIZE(Factors); Factor++)
        DROP(Blends[Factor]);
    DROP(Context);
    DROP(Device);
}
