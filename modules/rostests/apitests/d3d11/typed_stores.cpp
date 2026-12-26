/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests what compute shaders store in textures of every typed format
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <stdio.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wine/test.h>

#define DROP(p) do { if (p) { (p)->Release(); (p) = NULL; } } while (0)
#define WIDTH 70
#define HEIGHT 34

enum { UNORM, SNORM, UINTS, SINTS, FLOATS, KINDS };
static const char *const Types[KINDS] = { "unorm float4", "snorm float4", "uint4", "int4", "float4" };

/* The bits of the channels in memory order, and the channels of the shader that they hold. */
static const struct
{
    DXGI_FORMAT Format;
    UINT Kind;
    BYTE Bits[4];
    BYTE Swapped;
} Formats[] =
{
    { DXGI_FORMAT_R8_UNORM, UNORM, { 8 } }, { DXGI_FORMAT_R8_SNORM, SNORM, { 8 } },
    { DXGI_FORMAT_R8_UINT, UINTS, { 8 } }, { DXGI_FORMAT_R8_SINT, SINTS, { 8 } },
    { DXGI_FORMAT_R8G8_UNORM, UNORM, { 8, 8 } }, { DXGI_FORMAT_R8G8_SNORM, SNORM, { 8, 8 } },
    { DXGI_FORMAT_R8G8_UINT, UINTS, { 8, 8 } }, { DXGI_FORMAT_R8G8_SINT, SINTS, { 8, 8 } },
    { DXGI_FORMAT_R8G8B8A8_UNORM, UNORM, { 8, 8, 8, 8 } }, { DXGI_FORMAT_R8G8B8A8_SNORM, SNORM, { 8, 8, 8, 8 } },
    { DXGI_FORMAT_R8G8B8A8_UINT, UINTS, { 8, 8, 8, 8 } }, { DXGI_FORMAT_R8G8B8A8_SINT, SINTS, { 8, 8, 8, 8 } },
    { DXGI_FORMAT_B8G8R8A8_UNORM, UNORM, { 8, 8, 8, 8 }, TRUE },
    { DXGI_FORMAT_R10G10B10A2_UNORM, UNORM, { 10, 10, 10, 2 } }, { DXGI_FORMAT_R10G10B10A2_UINT, UINTS, { 10, 10, 10, 2 } },
    { DXGI_FORMAT_R11G11B10_FLOAT, FLOATS, { 11, 11, 10 } },
    { DXGI_FORMAT_R16_UNORM, UNORM, { 16 } }, { DXGI_FORMAT_R16_SNORM, SNORM, { 16 } }, { DXGI_FORMAT_R16_FLOAT, FLOATS, { 16 } },
    { DXGI_FORMAT_R16_UINT, UINTS, { 16 } }, { DXGI_FORMAT_R16_SINT, SINTS, { 16 } },
    { DXGI_FORMAT_R16G16_UNORM, UNORM, { 16, 16 } }, { DXGI_FORMAT_R16G16_SNORM, SNORM, { 16, 16 } }, { DXGI_FORMAT_R16G16_FLOAT, FLOATS, { 16, 16 } },
    { DXGI_FORMAT_R16G16_UINT, UINTS, { 16, 16 } }, { DXGI_FORMAT_R16G16_SINT, SINTS, { 16, 16 } },
    { DXGI_FORMAT_R16G16B16A16_UNORM, UNORM, { 16, 16, 16, 16 } }, { DXGI_FORMAT_R16G16B16A16_SNORM, SNORM, { 16, 16, 16, 16 } },
    { DXGI_FORMAT_R16G16B16A16_FLOAT, FLOATS, { 16, 16, 16, 16 } },
    { DXGI_FORMAT_R16G16B16A16_UINT, UINTS, { 16, 16, 16, 16 } }, { DXGI_FORMAT_R16G16B16A16_SINT, SINTS, { 16, 16, 16, 16 } },
    { DXGI_FORMAT_R32_FLOAT, FLOATS, { 32 } }, { DXGI_FORMAT_R32_UINT, UINTS, { 32 } }, { DXGI_FORMAT_R32_SINT, SINTS, { 32 } },
    { DXGI_FORMAT_R32G32_FLOAT, FLOATS, { 32, 32 } }, { DXGI_FORMAT_R32G32_UINT, UINTS, { 32, 32 } }, { DXGI_FORMAT_R32G32_SINT, SINTS, { 32, 32 } },
    { DXGI_FORMAT_R32G32B32A32_FLOAT, FLOATS, { 32, 32, 32, 32 } }, { DXGI_FORMAT_R32G32B32A32_UINT, UINTS, { 32, 32, 32, 32 } },
    { DXGI_FORMAT_R32G32B32A32_SINT, SINTS, { 32, 32, 32, 32 } },
};

typedef struct
{
    UINT Step[4];
    UINT Mask[4];
    INT Bias[4];
    float Scale[4];
} STORE_PATTERN;

static const char Source[] =
    "cbuffer Pattern : register(b0) { uint4 Step; uint4 Mask; int4 Bias; float4 Scale; };\n"
    "int4 Texel(uint2 At) { return int4((At.x * Step.x + At.y * Step.y + uint4(0, 1, 2, 3) * Step.z) & Mask) + Bias; }\n"
    "RWTexture2D<TYPE> Target : register(u0);\n"
    "Texture2D<PLAIN> Texture : register(t0);\n"
    "RWStructuredBuffer<int4> Result : register(u1);\n"
    "[numthreads(GROUP, GROUP, 1)] void Store(uint3 Id : SV_DispatchThreadID)\n"
    "{\n"
    "    if (Id.x < 70 && Id.y < 34 && !((Id.x + Id.y) & Step.w)) Target[Id.xy] = PLAIN(Texel(Id.xy) * SCALE);\n"
    "}\n"
    "[numthreads(GROUP, GROUP, 1)] void Load(uint3 Id : SV_DispatchThreadID)\n"
    "{\n"
    "    if (Id.x < 70 && Id.y < 34) Result[Id.y * 70 + Id.x] = int4(ROUND(Texture[Id.xy] / SCALE));\n"
    "}\n";

static ID3D11Device *Device;
static ID3D11DeviceContext *Context;

static ID3D11ComputeShader *MakeShader(const char *Entry, UINT Kind, const char *Group)
{
    const BOOL Whole = Kind == UINTS || Kind == SINTS;
    const D3D_SHADER_MACRO Macros[] =
    {
        { "TYPE", Types[Kind] }, { "PLAIN", Whole ? Types[Kind] : "float4" }, { "SCALE", Whole ? "1" : "Scale" },
        { "ROUND", Whole ? "" : "round" }, { "GROUP", Group }, { NULL, NULL },
    };
    ID3D11ComputeShader *Shader = NULL;
    ID3DBlob *Code = NULL, *Messages = NULL;
    HRESULT Hr;

    Hr = D3DCompile(Source, sizeof(Source) - 1, NULL, Macros, NULL, Entry, "cs_5_0", 0, 0, &Code, &Messages);
    ok(Hr == S_OK, "%s %s: %#lx %s\n", Entry, Types[Kind], Hr, Messages ? (const char *)Messages->GetBufferPointer() : "");
    if (Code)
        Device->CreateComputeShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Shader);
    ok(!!Shader, "%s %s: no shader\n", Entry, Types[Kind]);
    DROP(Messages);
    DROP(Code);
    return Shader;
}

static ID3D11Buffer *MakeBuffer(UINT Size, D3D11_USAGE Usage, UINT Bind, UINT Access, UINT Stride)
{
    const D3D11_BUFFER_DESC Desc = { Size, Usage, Bind, Access, Stride ? (UINT)D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0, Stride };
    ID3D11Buffer *Buffer = NULL;

    Device->CreateBuffer(&Desc, NULL, &Buffer);
    ok(!!Buffer, "no buffer of %u bytes\n", Size);
    return Buffer;
}

/* The numbers of the pattern are small enough for every float to be exact. */
static UINT EncodeFloat(INT Value, UINT Bits)
{
    const UINT Fraction = Bits == 16 ? 10 : Bits - 5;
    union { float Number; UINT Word; } Pun = { (float)Value };

    if (Bits == 32 || !Value)
        return Pun.Word;
    return (((Pun.Word >> 23) & 0xff) - 127 + 15) << Fraction | ((Pun.Word & 0x7fffff) >> (23 - Fraction));
}

static INT Texel(const STORE_PATTERN *Pattern, UINT X, UINT Y, UINT Channel)
{
    if ((X + Y) & Pattern->Step[3])
        return 0;
    return (INT)((X * Pattern->Step[0] + Y * Pattern->Step[1] + Channel * Pattern->Step[2]) & Pattern->Mask[Channel]) + Pattern->Bias[Channel];
}

static UINT ReadBits(const BYTE *Row, UINT First, UINT Count)
{
    UINT Value = 0;

    for (UINT Bit = 0; Bit < Count; Bit++)
        Value |= (UINT)((Row[(First + Bit) / 8] >> ((First + Bit) % 8)) & 1) << Bit;
    return Value;
}

static void CheckMemory(UINT Entry, const STORE_PATTERN *Pattern, ID3D11Texture2D *Staging, const char *Name)
{
    D3D11_MAPPED_SUBRESOURCE Map = {};
    UINT Wrong = 0, Bits = 0;

    for (UINT Channel = 0; Channel < 4; Channel++)
        Bits += Formats[Entry].Bits[Channel];
    if (FAILED(Context->Map(Staging, 0, D3D11_MAP_READ, 0, &Map)))
    {
        ok(FALSE, "%s: no map\n", Name);
        return;
    }
    for (UINT Y = 0; Y < HEIGHT; Y++)
    {
        const BYTE *const Row = (const BYTE *)Map.pData + Y * Map.RowPitch;

        for (UINT X = 0; X < WIDTH; X++)
        {
            for (UINT Channel = 0, First = X * Bits; Channel < 4 && Formats[Entry].Bits[Channel]; First += Formats[Entry].Bits[Channel++])
            {
                const UINT Size = Formats[Entry].Bits[Channel], All = Size == 32 ? ~0u : (1u << Size) - 1;
                const INT Value = Texel(Pattern, X, Y, Formats[Entry].Swapped && Channel != 3 ? 2 - Channel : Channel);
                const UINT Expected = (Formats[Entry].Kind == FLOATS ? EncodeFloat(Value, Size) : (UINT)Value) & All;
                const UINT Got = ReadBits(Row, First, Size);

                if (Got == Expected)
                    continue;
                if (!Wrong++)
                    trace("%s: first at %u,%u channel %u: %#x, expected %#x\n", Name, X, Y, Channel, Got, Expected);
            }
        }
    }
    Context->Unmap(Staging, 0);
    ok(!Wrong, "%s: %u channels differ in memory\n", Name, Wrong);
}

static void CheckLoads(UINT Entry, const STORE_PATTERN *Pattern, ID3D11Buffer *Staging, const char *Name)
{
    D3D11_MAPPED_SUBRESOURCE Map = {};
    UINT Wrong = 0;

    if (FAILED(Context->Map(Staging, 0, D3D11_MAP_READ, 0, &Map)))
    {
        ok(FALSE, "%s: no map of the result\n", Name);
        return;
    }
    for (UINT Y = 0; Y < HEIGHT; Y++)
    {
        for (UINT X = 0; X < WIDTH; X++)
        {
            for (UINT Channel = 0; Channel < 4 && Formats[Entry].Bits[Channel]; Channel++)
            {
                const INT Got = ((const INT *)Map.pData)[(Y * WIDTH + X) * 4 + Channel], Expected = Texel(Pattern, X, Y, Channel);

                if (Got == Expected)
                    continue;
                if (!Wrong++)
                    trace("%s: first load at %u,%u channel %u: %d, expected %d\n", Name, X, Y, Channel, Got, Expected);
            }
        }
    }
    Context->Unmap(Staging, 0);
    ok(!Wrong, "%s: %u channels differ when loaded\n", Name, Wrong);
}

static void CheckFormat(UINT Entry, UINT Group, ID3D11ComputeShader *Store, ID3D11ComputeShader *Load, ID3D11Buffer *Constants, ID3D11Buffer *Result, ID3D11Buffer *Copy)
{
    static const UINT Steps[][3] = { { 1, 8, 5 }, { 37, 101, 61 } };
    static const UINT Zero[4] = {};
    const UINT Kind = Formats[Entry].Kind, Threads = Group ? 8 : 1;

    for (UINT Case = 0; Case < 8; Case++)
    {
        const BOOL Every = !(Case & 2);
        D3D11_TEXTURE2D_DESC Desc = { WIDTH, HEIGHT, 1, 1, Formats[Entry].Format, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS };
        D3D11_UNORDERED_ACCESS_VIEW_DESC BufferView = { DXGI_FORMAT_UNKNOWN, D3D11_UAV_DIMENSION_BUFFER };
        ID3D11Texture2D *Texture = NULL, *Staging = NULL;
        ID3D11UnorderedAccessView *Views[2] = {};
        ID3D11ShaderResourceView *Shown = NULL;
        ID3D11UnorderedAccessView *const None[2] = {};
        ID3D11ShaderResourceView *const Nothing = NULL;
        STORE_PATTERN Pattern = {};
        char Name[96];

        if (Case & 4)
            Desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        sprintf(Name, "format %u, bind %#x, pattern %u, %s, group %u", Formats[Entry].Format, Desc.BindFlags, Case & 1, Every ? "every texel" : "half", Threads);
        for (UINT Channel = 0; Channel < 4; Channel++)
        {
            const UINT Bits = Formats[Entry].Bits[Channel], Used = Kind == FLOATS ? 6 : Bits > 16 ? 16 : Bits;
            const BOOL Signed = Kind == SNORM || Kind == SINTS;

            Pattern.Mask[Channel] = Used ? (1u << (Used - Signed)) - 1 : 0;
            Pattern.Bias[Channel] = Kind == SINTS ? -(INT)(Pattern.Mask[Channel] / 2) : 0;
            Pattern.Scale[Channel] = Kind == FLOATS || !Used ? 1.0f : 1.0f / Pattern.Mask[Channel];
        }
        memcpy(Pattern.Step, Steps[Case & 1], sizeof(Steps[0]));
        Pattern.Step[3] = !Every;
        Context->UpdateSubresource(Constants, 0, NULL, &Pattern, 0, 0);

        Device->CreateTexture2D(&Desc, NULL, &Texture);
        ok(!!Texture, "%s: no texture\n", Name);
        if (!Texture)
            continue;
        BufferView.Buffer.NumElements = WIDTH * HEIGHT;
        Device->CreateUnorderedAccessView(Texture, NULL, &Views[0]);
        Device->CreateUnorderedAccessView(Result, &BufferView, &Views[1]);
        if (Desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)
            Device->CreateShaderResourceView(Texture, NULL, &Shown);
        Desc.BindFlags = 0;
        Desc.Usage = D3D11_USAGE_STAGING;
        Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Device->CreateTexture2D(&Desc, NULL, &Staging);
        ok(Views[0] && Views[1] && Staging, "%s: no views\n", Name);

        if (Views[0] && Views[1] && Staging)
        {
            Context->ClearUnorderedAccessViewUint(Views[0], Zero);
            Context->CSSetConstantBuffers(0, 1, &Constants);
            Context->CSSetUnorderedAccessViews(0, 2, Views, NULL);
            Context->CSSetShader(Store, NULL, 0);
            Context->Dispatch((WIDTH + Threads - 1) / Threads, (HEIGHT + Threads - 1) / Threads, 1);
            Context->CopyResource(Staging, Texture);
            CheckMemory(Entry, &Pattern, Staging, Name);
            if (Shown)
            {
                Context->CSSetUnorderedAccessViews(0, 1, None, NULL);
                Context->CSSetShaderResources(0, 1, &Shown);
                Context->CSSetShader(Load, NULL, 0);
                Context->Dispatch((WIDTH + Threads - 1) / Threads, (HEIGHT + Threads - 1) / Threads, 1);
                Context->CSSetShaderResources(0, 1, &Nothing);
                Context->CopyResource(Copy, Result);
                CheckLoads(Entry, &Pattern, Copy, Name);
            }
            Context->CSSetUnorderedAccessViews(0, 2, None, NULL);
        }
        DROP(Staging);
        DROP(Shown);
        DROP(Views[1]);
        DROP(Views[0]);
        DROP(Texture);
    }
}

START_TEST(typed_stores)
{
    static const D3D_FEATURE_LEVEL Level = D3D_FEATURE_LEVEL_11_0;
    ID3D11ComputeShader *Stores[KINDS][2], *Loads[KINDS][2];
    ID3D11Buffer *Constants, *Result, *Copy;
    const UINT Size = WIDTH * HEIGHT * 4 * sizeof(INT);

    if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &Level, 1, D3D11_SDK_VERSION, &Device, NULL, &Context)))
    {
        skip("no Direct3D 11.0 device\n");
        return;
    }
    Constants = MakeBuffer(sizeof(STORE_PATTERN), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0);
    Result = MakeBuffer(Size, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 4 * sizeof(INT));
    Copy = MakeBuffer(Size, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0);
    for (UINT Index = 0; Index < KINDS * 2; Index++)
    {
        Stores[Index / 2][Index % 2] = MakeShader("Store", Index / 2, Index % 2 ? "8" : "1");
        Loads[Index / 2][Index % 2] = MakeShader("Load", Index / 2, Index % 2 ? "8" : "1");
    }
    for (UINT Entry = 0; Entry < ARRAYSIZE(Formats) && Constants && Result && Copy; Entry++)
    {
        const UINT Kind = Formats[Entry].Kind;
        UINT Support = 0;

        Device->CheckFormatSupport(Formats[Entry].Format, &Support);
        if (!(Support & D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW))
        {
            skip("format %u has no typed stores\n", Formats[Entry].Format);
            continue;
        }
        for (UINT Group = 0; Group < 2; Group++)
            if (Stores[Kind][Group] && Loads[Kind][Group])
                CheckFormat(Entry, Group, Stores[Kind][Group], Loads[Kind][Group], Constants, Result, Copy);
    }
    for (UINT Index = 0; Index < KINDS * 2; Index++)
    {
        DROP(Loads[Index / 2][Index % 2]);
        DROP(Stores[Index / 2][Index % 2]);
    }
    DROP(Copy);
    DROP(Result);
    DROP(Constants);
    DROP(Context);
    DROP(Device);
}
