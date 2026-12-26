/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Compares pictures of the Direct3D 11 video processor with a model
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <math.h>
#include <stdio.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <wine/test.h>

#define DROP(p) do { if (p) { (p)->Release(); (p) = NULL; } } while (0)
#define IN_WIDTH 64
#define IN_HEIGHT 48
#define BLOCK 8
#define OUT_WIDTH 96
#define OUT_HEIGHT 80
#define CASES 400
#define SLICES 2
#define TOLERANCE (2.1 / 255)

typedef struct
{
    double R, G, B, A;
} COLOR;

typedef struct
{
    DXGI_FORMAT Format;
    BOOL YCbCr, Alpha, Output;
} FORMAT;

static const FORMAT Formats[] =
{
    { DXGI_FORMAT_NV12, TRUE, FALSE, TRUE },
    { DXGI_FORMAT_YUY2, TRUE, FALSE, FALSE },
    { DXGI_FORMAT_R8G8B8A8_UNORM, FALSE, TRUE, TRUE },
    { DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, TRUE, TRUE },
    { DXGI_FORMAT_B8G8R8X8_UNORM, FALSE, FALSE, TRUE },
    { DXGI_FORMAT_R10G10B10A2_UNORM, FALSE, TRUE, TRUE },
    { DXGI_FORMAT_R16G16B16A16_FLOAT, FALSE, TRUE, TRUE },
};

typedef struct
{
    BOOL YCbCr, Full, Bt709, Named;
} SPACE;

typedef struct
{
    const FORMAT *Format;
    SPACE Space;
    RECT Source, Dest;
    UINT Rotation, Slice;
    BOOL MirrorX, MirrorY, Blend;
    float Alpha;
    COLOR Colors[IN_HEIGHT / BLOCK][IN_WIDTH / BLOCK];
    ID3D11Texture2D *Texture;
    ID3D11VideoProcessorInputView *View;
} STREAM;

static ID3D11Device *Device;
static ID3D11DeviceContext *Context;
static ID3D11VideoDevice *Video;
static ID3D11VideoContext *VideoContext;
static ID3D11VideoContext1 *VideoContext1;
static UINT State = 1;

static UINT Random(UINT Limit)
{
    State = State * 1664525 + 1013904223;
    return (State >> 8) % Limit;
}

static double Clamp(double Value)
{
    return Value < 0 ? 0 : Value > 1 ? 1 : Value;
}

static void Encode(const SPACE *Space, const COLOR *Color, double Codes[3])
{
    const double Kr = Space->Bt709 ? 0.2126 : 0.299, Kb = Space->Bt709 ? 0.0722 : 0.114;
    const double Y = Kr * Color->R + (1 - Kr - Kb) * Color->G + Kb * Color->B;

    if (!Space->YCbCr)
    {
        Codes[0] = Color->R, Codes[1] = Color->G, Codes[2] = Color->B;
        for (UINT i = 0; i < 3 && !Space->Full; ++i)
            Codes[i] = (16 + 219 * Codes[i]) / 255;
        return;
    }
    Codes[0] = Space->Full ? Y : (16 + 219 * Y) / 255;
    Codes[1] = (128 + (Space->Full ? 255 : 224) * (Color->B - Y) / (2 - 2 * Kb)) / 255;
    Codes[2] = (128 + (Space->Full ? 255 : 224) * (Color->R - Y) / (2 - 2 * Kr)) / 255;
}

static void Decode(const SPACE *Space, const double Codes[3], COLOR *Color)
{
    const double Kr = Space->Bt709 ? 0.2126 : 0.299, Kb = Space->Bt709 ? 0.0722 : 0.114;
    double Y, U, V;

    if (!Space->YCbCr)
    {
        Color->R = Codes[0], Color->G = Codes[1], Color->B = Codes[2];
        return;
    }
    Y = Space->Full ? Codes[0] : (Codes[0] * 255 - 16) / 219;
    U = (Codes[1] * 255 - 128) / (Space->Full ? 255 : 224);
    V = (Codes[2] * 255 - 128) / (Space->Full ? 255 : 224);
    Color->B = Y + U * (2 - 2 * Kb);
    Color->R = Y + V * (2 - 2 * Kr);
    Color->G = (Y - Kr * Color->R - Kb * Color->B) / (1 - Kr - Kb);
}

static USHORT ToHalf(double Value)
{
    int Exponent;
    double Fraction;

    if (Value < 1.0 / 16384)
        return (USHORT)(Value * 16777216 + 0.5);
    Fraction = frexp(Value, &Exponent);
    return (USHORT)(((Exponent + 14) << 10) + (UINT)((Fraction * 2 - 1) * 1024 + 0.5));
}

static double FromHalf(USHORT Half)
{
    const UINT Exponent = Half >> 10 & 31, Fraction = Half & 1023;
    const double Value = Exponent ? ldexp(1 + Fraction / 1024.0, (int)Exponent - 15) : ldexp(Fraction / 1024.0, -14);

    return Half & 0x8000 ? -Value : Value;
}

static UINT PixelBytes(DXGI_FORMAT Format)
{
    return Format == DXGI_FORMAT_NV12 ? 1 : Format == DXGI_FORMAT_YUY2 ? 2 : Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4;
}

/* Fills the blocks and keeps the colors that the stored numbers stand for */
static void FillPicture(STREAM *Stream, BYTE *Data)
{
    const DXGI_FORMAT Format = Stream->Format->Format;
    const UINT Pitch = IN_WIDTH * PixelBytes(Format), Max = Format == DXGI_FORMAT_R10G10B10A2_UNORM ? 1023 : 255;

    for (UINT By = 0; By < IN_HEIGHT / BLOCK; ++By)
    {
        for (UINT Bx = 0; Bx < IN_WIDTH / BLOCK; ++Bx)
        {
            COLOR *Color = &Stream->Colors[By][Bx];
            const UINT Alpha = Stream->Format->Alpha && Stream->Blend ? Random(4) : 3;
            double Codes[3];
            UINT Ints[3];

            Color->R = Random(5) / 4.0, Color->G = Random(5) / 4.0, Color->B = Random(5) / 4.0, Color->A = Alpha / 3.0;
            Encode(&Stream->Space, Color, Codes);
            for (UINT i = 0; i < 3; ++i)
            {
                Ints[i] = (UINT)(Clamp(Codes[i]) * Max + 0.5);
                Codes[i] = (double)Ints[i] / Max;
            }
            Decode(&Stream->Space, Codes, Color);

            for (UINT y = By * BLOCK; y < (By + 1) * BLOCK; ++y)
            {
                for (UINT x = Bx * BLOCK; x < (Bx + 1) * BLOCK; ++x)
                {
                    BYTE *Pixel = Data + y * Pitch + x * PixelBytes(Format);
                    BYTE *Chroma = Data + (IN_HEIGHT + y / 2) * Pitch + x;

                    switch (Format)
                    {
                    case DXGI_FORMAT_NV12:
                        Pixel[0] = (BYTE)Ints[0];
                        *Chroma = (BYTE)Ints[1 + (x & 1)];
                        break;
                    case DXGI_FORMAT_YUY2:
                        Pixel[0] = (BYTE)Ints[0];
                        Pixel[1] = (BYTE)Ints[1 + (x & 1)];
                        break;
                    case DXGI_FORMAT_R8G8B8A8_UNORM:
                        Pixel[0] = (BYTE)Ints[0], Pixel[1] = (BYTE)Ints[1], Pixel[2] = (BYTE)Ints[2], Pixel[3] = (BYTE)(Alpha * 85);
                        break;
                    case DXGI_FORMAT_B8G8R8A8_UNORM:
                        Pixel[0] = (BYTE)Ints[2], Pixel[1] = (BYTE)Ints[1], Pixel[2] = (BYTE)Ints[0], Pixel[3] = (BYTE)(Alpha * 85);
                        break;
                    case DXGI_FORMAT_B8G8R8X8_UNORM:
                        Pixel[0] = (BYTE)Ints[2], Pixel[1] = (BYTE)Ints[1], Pixel[2] = (BYTE)Ints[0], Pixel[3] = (BYTE)Random(256);
                        break;
                    case DXGI_FORMAT_R10G10B10A2_UNORM:
                        *(UINT *)Pixel = Ints[0] | Ints[1] << 10 | Ints[2] << 20 | Alpha << 30;
                        break;
                    default:
                        for (UINT i = 0; i < 3; ++i)
                            ((USHORT *)Pixel)[i] = ToHalf(Codes[i]);
                        ((USHORT *)Pixel)[3] = ToHalf(Alpha / 3.0);
                        break;
                    }
                }
            }
        }
    }
}

static D3D11_VIDEO_PROCESSOR_COLOR_SPACE OldSpace(const SPACE *Space)
{
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE Old = {};

    Old.RGB_Range = !Space->Full;
    Old.YCbCr_Matrix = Space->Bt709;
    Old.Nominal_Range = Space->Full ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255 : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
    return Old;
}

static DXGI_COLOR_SPACE_TYPE NewSpace(const SPACE *Space)
{
    if (!Space->YCbCr)
        return Space->Full ? DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 : DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709;
    if (Space->Bt709)
        return Space->Full ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709;
    return Space->Full ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601;
}

static SPACE RandomSpace(const FORMAT *Format, BOOL Output)
{
    SPACE Space = {};

    Space.YCbCr = Format->YCbCr;
    Space.Full = Format->YCbCr || Output ? Random(2) : TRUE;
    Space.Bt709 = Random(2);
    Space.Named = VideoContext1 && Random(2);
    return Space;
}

static BOOL MakeStream(ID3D11VideoProcessorEnumerator *Enumerator, STREAM *Stream, BOOL Even, BOOL First)
{
    static const UINT Binds[] = { 0, D3D11_BIND_DECODER, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE };
    static BYTE Data[SLICES][IN_WIDTH * 8 * (IN_HEIGHT + IN_HEIGHT / 2)];
    D3D11_TEXTURE2D_DESC Desc = { IN_WIDTH, IN_HEIGHT, 1, SLICES, DXGI_FORMAT_UNKNOWN, { 1, 0 }, D3D11_USAGE_DEFAULT, 0, 0, 0 };
    D3D11_SUBRESOURCE_DATA Initial[SLICES] = {};
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ViewDesc = {};
    const UINT Step = Even ? 2 : 1;
    UINT Bx, By;
    HRESULT Hr;

    memset(Stream, 0, sizeof(*Stream));
    Stream->Format = &Formats[Random(ARRAYSIZE(Formats))];
    Stream->Space = RandomSpace(Stream->Format, FALSE);
    Stream->Slice = Random(SLICES);
    Stream->Rotation = Random(3) ? 0 : Random(4);
    Stream->MirrorX = VideoContext1 && !Random(4);
    Stream->MirrorY = VideoContext1 && !Random(4);
    Stream->Blend = First ? !Random(4) : Random(2);
    Stream->Alpha = Random(2) ? 1.0f : Random(5) / 4.0f;
    Bx = Random(IN_WIDTH / BLOCK - 1), By = Random(IN_HEIGHT / BLOCK - 1);
    SetRect(&Stream->Source, Bx * BLOCK, By * BLOCK, (Bx + 1 + Random(IN_WIDTH / BLOCK - Bx)) * BLOCK,
            (By + 1 + Random(IN_HEIGHT / BLOCK - By)) * BLOCK);
    if (!Random(3))
        SetRect(&Stream->Source, 0, 0, IN_WIDTH, IN_HEIGHT);
    Stream->Dest.left = ((int)Random(OUT_WIDTH) - 24) / (int)Step * (int)Step;
    Stream->Dest.top = ((int)Random(OUT_HEIGHT) - 20) / (int)Step * (int)Step;
    Stream->Dest.right = Stream->Dest.left + (4 + Random(OUT_WIDTH)) / Step * Step;
    Stream->Dest.bottom = Stream->Dest.top + (4 + Random(OUT_HEIGHT)) / Step * Step;

    for (UINT i = 0; i < SLICES; ++i)
    {
        /* The last one fills the colors that count */
        FillPicture(Stream, Data[(Stream->Slice + 1 + i) % SLICES]);
        Initial[i].pSysMem = Data[i];
        Initial[i].SysMemPitch = IN_WIDTH * PixelBytes(Stream->Format->Format);
    }
    Desc.Format = Stream->Format->Format;
    Desc.BindFlags = Desc.Format == DXGI_FORMAT_NV12 ? Binds[Random(3)] : Desc.Format == DXGI_FORMAT_YUY2 ? 0 : Binds[Random(2) * 2];
    Hr = Device->CreateTexture2D(&Desc, Initial, &Stream->Texture);
    ok(Hr == S_OK, "format %u, bind %#x: texture %#lx\n", Desc.Format, Desc.BindFlags, Hr);
    if (!Stream->Texture)
        return FALSE;
    ViewDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    ViewDesc.Texture2D.ArraySlice = Stream->Slice;
    Hr = Video->CreateVideoProcessorInputView(Stream->Texture, Enumerator, &ViewDesc, &Stream->View);
    ok(Hr == S_OK, "format %u, bind %#x: input view %#lx\n", Desc.Format, Desc.BindFlags, Hr);
    return !!Stream->View;
}

/* Finds what a stream shows at a pixel, FALSE near the edge of two blocks */
static BOOL Lookup(const STREAM *Stream, UINT x, UINT y, COLOR *Color)
{
    double u = (x + 0.5 - Stream->Dest.left) / (Stream->Dest.right - Stream->Dest.left);
    double v = (y + 0.5 - Stream->Dest.top) / (Stream->Dest.bottom - Stream->Dest.top);
    double s, t, Rest;

    if (Stream->MirrorX)
        u = 1 - u;
    if (Stream->MirrorY)
        v = 1 - v;
    switch (Stream->Rotation)
    {
    case D3D11_VIDEO_PROCESSOR_ROTATION_90: s = v, t = 1 - u; break;
    case D3D11_VIDEO_PROCESSOR_ROTATION_180: s = 1 - u, t = 1 - v; break;
    case D3D11_VIDEO_PROCESSOR_ROTATION_270: s = 1 - v, t = u; break;
    default: s = u, t = v; break;
    }
    s = (Stream->Source.left + s * (Stream->Source.right - Stream->Source.left)) / BLOCK;
    t = (Stream->Source.top + t * (Stream->Source.bottom - Stream->Source.top)) / BLOCK;
    *Color = Stream->Colors[(int)t][(int)s];
    Rest = s - floor(s);
    if (Rest < 0.3 || Rest > 0.7)
        return FALSE;
    Rest = t - floor(t);
    return Rest >= 0.3 && Rest <= 0.7;
}

static BOOL Inside(const RECT *Rect, UINT x, UINT y)
{
    const POINT Point = { (LONG)x, (LONG)y };

    return PtInRect(Rect, Point);
}

/* Returns what the output shows, FALSE if that depends on the filter */
static BOOL Model(const STREAM *Streams, UINT Count, const RECT *Target, const COLOR *Background, const COLOR *Old, UINT x, UINT y,
                  COLOR *Color)
{
    BOOL Known = TRUE;

    if (!Inside(Target, x, y))
    {
        *Color = *Old;
        return TRUE;
    }
    *Color = *Background;
    for (UINT i = 0; i < Count; ++i)
    {
        const STREAM *Stream = &Streams[i];
        COLOR New;
        BOOL Clear;
        double Alpha;

        if (!Inside(&Stream->Dest, x, y))
            continue;
        Clear = Lookup(Stream, x, y, &New);
        Alpha = Stream->Blend ? New.A * Stream->Alpha : 1;
        Known = Clear && (Known || !Stream->Blend);
        Color->R += (New.R - Color->R) * Alpha;
        Color->G += (New.G - Color->G) * Alpha;
        Color->B += (New.B - Color->B) * Alpha;
    }
    Color->A = 1;
    return Known;
}

static void ReadPixel(DXGI_FORMAT Format, const BYTE *Data, UINT Pitch, UINT x, UINT y, double Codes[4])
{
    const BYTE *Pixel = Data + y * Pitch + x * PixelBytes(Format), *Chroma = Data + (OUT_HEIGHT + y / 2) * Pitch + x / 2 * 2;

    Codes[3] = 1;
    switch (Format)
    {
    case DXGI_FORMAT_NV12:
        Codes[0] = Pixel[0] / 255.0, Codes[1] = Chroma[0] / 255.0, Codes[2] = Chroma[1] / 255.0;
        break;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
        Codes[0] = Pixel[0] / 255.0, Codes[1] = Pixel[1] / 255.0, Codes[2] = Pixel[2] / 255.0, Codes[3] = Pixel[3] / 255.0;
        break;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
        Codes[3] = Pixel[3] / 255.0;
        /* fall through */
    case DXGI_FORMAT_B8G8R8X8_UNORM:
        Codes[0] = Pixel[2] / 255.0, Codes[1] = Pixel[1] / 255.0, Codes[2] = Pixel[0] / 255.0;
        break;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        for (UINT i = 0; i < 3; ++i)
            Codes[i] = (*(const UINT *)Pixel >> i * 10 & 1023) / 1023.0;
        Codes[3] = (*(const UINT *)Pixel >> 30) / 3.0;
        break;
    default:
        for (UINT i = 0; i < 4; ++i)
            Codes[i] = FromHalf(((const USHORT *)Pixel)[i]);
        break;
    }
}

static void CheckPicture(UINT Case, const FORMAT *Format, const SPACE *Space, const STREAM *Streams, UINT Count, const RECT *Target,
                         const COLOR *Background, const COLOR *Old, const BYTE *Data, UINT Pitch)
{
    UINT Wrong = 0, Checked = 0, BadX = 0, BadY = 0;
    double Got[4], Want[4], FirstGot[4] = {}, FirstWant[4] = {};
    char Text[400] = "";

    for (UINT y = 0; y < OUT_HEIGHT; ++y)
    {
        for (UINT x = 0; x < OUT_WIDTH; ++x)
        {
            COLOR Color, Other;
            UINT Channels = 4;
            BOOL Same = TRUE;

            if (!Model(Streams, Count, Target, Background, Old, x, y, &Color))
                continue;
            /* Four pixels share the color difference */
            for (UINT i = 1; Format->YCbCr && i < 4; ++i)
            {
                if (!Model(Streams, Count, Target, Background, Old, x ^ (i & 1), y ^ (i >> 1), &Other) || memcmp(&Color, &Other, sizeof(Color)))
                    Channels = 1;
            }
            Encode(Space, &Color, Want);
            Want[3] = Inside(Target, x, y) ? 1 : Old->A;
            ReadPixel(Format->Format, Data, Pitch, x, y, Got);
            for (UINT i = 0; i < Channels; ++i)
                Same &= fabs(Got[i] - Clamp(Want[i])) <= TOLERANCE || (i == 3 && !Format->Alpha);
            ++Checked;
            if (!Same && !Wrong++)
            {
                BadX = x, BadY = y;
                memcpy(FirstGot, Got, sizeof(Got));
                memcpy(FirstWant, Want, sizeof(Want));
            }
        }
    }
    for (UINT i = 0; Wrong && i < Count; ++i)
    {
        const STREAM *s = &Streams[i];
        sprintf(Text + strlen(Text), " [format %u, full %d, 709 %d, named %d, slice %u, (%ld,%ld)-(%ld,%ld) to (%ld,%ld)-(%ld,%ld), turn %u, mirror %d %d, blend %d %.2f]",
                s->Format->Format, s->Space.Full, s->Space.Bt709, s->Space.Named, s->Slice, s->Source.left, s->Source.top, s->Source.right,
                s->Source.bottom, s->Dest.left, s->Dest.top, s->Dest.right, s->Dest.bottom, s->Rotation, s->MirrorX, s->MirrorY, s->Blend,
                s->Alpha);
    }
    ok(!Wrong, "case %u, output %u, full %d, 709 %d, named %d, target (%ld,%ld)-(%ld,%ld):%s %u of %u wrong, %u,%u: %.3f %.3f %.3f %.3f, expected %.3f %.3f %.3f %.3f\n",
       Case, Format->Format, Space->Full, Space->Bt709, Space->Named, Target->left, Target->top, Target->right, Target->bottom, Text, Wrong,
       Checked, BadX, BadY, FirstGot[0], FirstGot[1], FirstGot[2], FirstGot[3], FirstWant[0], FirstWant[1], FirstWant[2], FirstWant[3]);
}

static void TestCase(ID3D11VideoProcessorEnumerator *Enumerator, ID3D11VideoProcessor *Processor, UINT Case)
{
    const D3D11_VIDEO_PROCESSOR_ALPHA_FILL_MODE Fill = D3D11_VIDEO_PROCESSOR_ALPHA_FILL_MODE_OPAQUE;
    static const float OldColor[4] = { 0.5f, 0.5f, 0.5f, 1 / 3.0f };
    D3D11_TEXTURE2D_DESC Desc = { OUT_WIDTH, OUT_HEIGHT, 1, 1, DXGI_FORMAT_UNKNOWN, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0 };
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ViewDesc = { D3D11_VPOV_DIMENSION_TEXTURE2D };
    COLOR Background = {}, Old = { 0.5, 0.5, 0.5, 1 / 3.0 };
    D3D11_VIDEO_PROCESSOR_STREAM Blt[2] = {};
    ID3D11VideoProcessorOutputView *View = NULL;
    ID3D11Texture2D *Output = NULL, *Staging = NULL;
    ID3D11RenderTargetView *Rtv = NULL;
    const UINT Count = Random(8) ? 1 + Random(2) : 0;
    RECT Target = { 0, 0, OUT_WIDTH, OUT_HEIGHT };
    D3D11_VIDEO_COLOR Color = {};
    D3D11_MAPPED_SUBRESOURCE Map;
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE Loose;
    STREAM Streams[2] = {};
    const FORMAT *Format;
    BOOL Clipped, Good = TRUE;
    SPACE Space;
    HRESULT Hr;

    do
        Format = &Formats[Random(ARRAYSIZE(Formats))];
    while (!Format->Output);
    Space = RandomSpace(Format, TRUE);
    Clipped = !Random(3);
    if (Clipped)
        SetRect(&Target, Random(20) * 2, Random(16) * 2, 48 + Random(24) * 2, 40 + Random(20) * 2);

    Desc.Format = Format->Format;
    Hr = Device->CreateTexture2D(&Desc, NULL, &Output);
    ok(Hr == S_OK, "case %u: output format %u %#lx\n", Case, Desc.Format, Hr);
    Desc.BindFlags = 0, Desc.Usage = D3D11_USAGE_STAGING, Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Hr = Device->CreateTexture2D(&Desc, NULL, &Staging);
    ok(Hr == S_OK, "case %u: readback format %u %#lx\n", Case, Desc.Format, Hr);
    if (Output && Staging)
    {
        Hr = Video->CreateVideoProcessorOutputView(Output, Enumerator, &ViewDesc, &View);
        ok(Hr == S_OK, "case %u: output view %#lx\n", Case, Hr);
    }
    for (UINT i = 0; i < Count; ++i)
        Good = Good && MakeStream(Enumerator, &Streams[i], Format->YCbCr, !i);
    if (!View || !Good)
        goto Done;

    /* A YCbCr output keeps no simple old color, so only its target rectangle is looked at */
    if (!Format->YCbCr)
    {
        Hr = Device->CreateRenderTargetView(Output, NULL, &Rtv);
        ok(Hr == S_OK, "case %u: render target %#lx\n", Case, Hr);
        if (Rtv)
            Context->ClearRenderTargetView(Rtv, OldColor);
        if (!Space.Full)
            Old.R = Old.G = Old.B = (0.5 * 255 - 16) / 219;
    }
    else
    {
        SetRect(&Target, 0, 0, OUT_WIDTH, OUT_HEIGHT);
        Clipped = FALSE;
    }

    if (!Format->YCbCr && !Space.Full)
        Color.RGBA.A = 1.0f;
    else
        Color.RGBA = { Random(5) / 4.0f, Random(5) / 4.0f, Random(5) / 4.0f, 1.0f };
    Background.R = Color.RGBA.R, Background.G = Color.RGBA.G, Background.B = Color.RGBA.B;
    VideoContext->VideoProcessorSetOutputTargetRect(Processor, Clipped, Clipped ? &Target : NULL);
    VideoContext->VideoProcessorSetOutputBackgroundColor(Processor, FALSE, &Color);
    VideoContext->VideoProcessorSetOutputAlphaFillMode(Processor, Fill, 0);
    Loose = OldSpace(&Space);
    if (Space.Named)
        VideoContext1->VideoProcessorSetOutputColorSpace1(Processor, NewSpace(&Space));
    else
        VideoContext->VideoProcessorSetOutputColorSpace(Processor, &Loose);
    for (UINT i = 0; i < Count; ++i)
    {
        const STREAM *s = &Streams[i];

        Loose = OldSpace(&s->Space);
        if (s->Space.Named)
            VideoContext1->VideoProcessorSetStreamColorSpace1(Processor, i, NewSpace(&s->Space));
        else
            VideoContext->VideoProcessorSetStreamColorSpace(Processor, i, &Loose);
        VideoContext->VideoProcessorSetStreamAutoProcessingMode(Processor, i, FALSE);
        VideoContext->VideoProcessorSetStreamSourceRect(Processor, i, TRUE, &s->Source);
        VideoContext->VideoProcessorSetStreamDestRect(Processor, i, TRUE, &s->Dest);
        VideoContext->VideoProcessorSetStreamAlpha(Processor, i, s->Blend, s->Alpha);
        VideoContext->VideoProcessorSetStreamRotation(Processor, i, s->Rotation != 0, (D3D11_VIDEO_PROCESSOR_ROTATION)s->Rotation);
        if (VideoContext1)
            VideoContext1->VideoProcessorSetStreamMirror(Processor, i, s->MirrorX || s->MirrorY, s->MirrorX, s->MirrorY);
        Blt[i].Enable = TRUE;
        Blt[i].pInputSurface = s->View;
    }
    Hr = VideoContext->VideoProcessorBlt(Processor, View, 0, Count, Blt);
    ok(Hr == S_OK, "case %u: blt %#lx\n", Case, Hr);
    Context->CopyResource(Staging, Output);
    Hr = Context->Map(Staging, 0, D3D11_MAP_READ, 0, &Map);
    ok(Hr == S_OK, "case %u: map %#lx\n", Case, Hr);
    if (Hr == S_OK)
    {
        CheckPicture(Case, Format, &Space, Streams, Count, &Target, &Background, &Old, (const BYTE *)Map.pData, Map.RowPitch);
        Context->Unmap(Staging, 0);
    }

Done:
    for (UINT i = 0; i < Count; ++i)
    {
        DROP(Streams[i].View);
        DROP(Streams[i].Texture);
    }
    DROP(View);
    DROP(Rtv);
    DROP(Output);
    DROP(Staging);
}

typedef struct
{
    ID3D11ComputeShader *Shader;
    ID3D11Buffer *Constants, *Values, *Readback;
    ID3D11Texture2D *Texture;
    ID3D11ShaderResourceView *Srv;
    ID3D11SamplerState *Sampler;
    ID3D11UnorderedAccessView *Uav;
} COMPUTE;

static BOOL BindCompute(COMPUTE *c)
{
    static const char Source[] =
        "cbuffer C : register(b0) { float4 k; };\n"
        "Texture2D<float> t : register(t0);\n"
        "SamplerState s : register(s0);\n"
        "RWStructuredBuffer<float4> u : register(u0);\n"
        "[numthreads(1, 1, 1)] void main() { u[0] += float4(k.x, t.SampleLevel(s, float2(1.25, 0.5), 0), t[uint2(1, 0)], 1); }\n";
    static const float Constants[4] = { 3 }, Texels[2] = { 5, 7 }, Zero[4] = {};
    const D3D11_TEXTURE2D_DESC TextureDesc = { 2, 1, 1, 1, DXGI_FORMAT_R32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
    D3D11_BUFFER_DESC Desc = { 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    D3D11_SUBRESOURCE_DATA Data = { Constants, 8, 0 };
    D3D11_SAMPLER_DESC SamplerDesc = {};
    ID3DBlob *Code = NULL;

    if (D3DCompile(Source, sizeof(Source) - 1, NULL, NULL, NULL, "main", "cs_5_0", 0, 0, &Code, NULL) == S_OK)
        Device->CreateComputeShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &c->Shader);
    DROP(Code);
    Device->CreateBuffer(&Desc, &Data, &c->Constants);
    Desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS, Desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, Desc.StructureByteStride = 16;
    Data.pSysMem = Zero;
    Device->CreateBuffer(&Desc, &Data, &c->Values);
    Desc = { 16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
    Device->CreateBuffer(&Desc, NULL, &c->Readback);
    Data.pSysMem = Texels;
    Device->CreateTexture2D(&TextureDesc, &Data, &c->Texture);
    /* The first of the two texels, past the right edge */
    SamplerDesc.AddressU = SamplerDesc.AddressV = SamplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    SamplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    Device->CreateSamplerState(&SamplerDesc, &c->Sampler);
    if (c->Texture)
        Device->CreateShaderResourceView(c->Texture, NULL, &c->Srv);
    if (c->Values)
        Device->CreateUnorderedAccessView(c->Values, NULL, &c->Uav);
    ok(c->Shader && c->Constants && c->Readback && c->Sampler && c->Srv && c->Uav, "compute objects are missing\n");
    if (!c->Shader || !c->Constants || !c->Readback || !c->Sampler || !c->Srv || !c->Uav)
        return FALSE;
    Context->CSSetShader(c->Shader, NULL, 0);
    Context->CSSetConstantBuffers(0, 1, &c->Constants);
    Context->CSSetShaderResources(0, 1, &c->Srv);
    Context->CSSetSamplers(0, 1, &c->Sampler);
    Context->CSSetUnorderedAccessViews(0, 1, &c->Uav, NULL);
    return TRUE;
}

static void CheckCompute(COMPUTE *c, UINT Runs)
{
    D3D11_MAPPED_SUBRESOURCE Map;

    Context->CopyResource(c->Readback, c->Values);
    if (Context->Map(c->Readback, 0, D3D11_MAP_READ, 0, &Map) == S_OK)
    {
        const float *Got = (const float *)Map.pData;

        ok(Got[0] == 3.0f * Runs && Got[1] == 5.0f * Runs && Got[2] == 7.0f * Runs && Got[3] == (float)Runs,
           "the compute shader between the pictures left %f %f %f %f after %u runs\n", Got[0], Got[1], Got[2], Got[3], Runs);
        Context->Unmap(c->Readback, 0);
    }
}

START_TEST(video_convert)
{
    static const D3D_FEATURE_LEVEL Level = D3D_FEATURE_LEVEL_11_0;
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC Content = {};
    ID3D11VideoProcessorEnumerator *Enumerator = NULL;
    ID3D11VideoProcessor *Processor = NULL;
    COMPUTE Compute = {};
    BOOL Bound;
    HRESULT Hr;

    Hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &Level, 1, D3D11_SDK_VERSION, &Device, NULL, &Context);
    if (FAILED(Hr))
    {
        skip("no device: %#lx\n", Hr);
        return;
    }
    Device->QueryInterface(IID_PPV_ARGS(&Video));
    Context->QueryInterface(IID_PPV_ARGS(&VideoContext));
    Content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    Content.InputWidth = IN_WIDTH, Content.InputHeight = IN_HEIGHT;
    Content.OutputWidth = OUT_WIDTH, Content.OutputHeight = OUT_HEIGHT;
    Content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    if (!Video || !VideoContext || FAILED(Video->CreateVideoProcessorEnumerator(&Content, &Enumerator)))
    {
        skip("no video processor\n");
        goto Done;
    }
    {
        ID3D11VideoProcessorEnumerator1 *Newer = NULL;

        if (Enumerator->QueryInterface(IID_PPV_ARGS(&Newer)) == S_OK)
            VideoContext->QueryInterface(IID_PPV_ARGS(&VideoContext1));
        else
            skip("no named color spaces and no mirrors\n");
        DROP(Newer);
    }
    Hr = Video->CreateVideoProcessor(Enumerator, 0, &Processor);
    ok(Hr == S_OK, "processor %#lx\n", Hr);
    if (Processor)
    {
        Bound = BindCompute(&Compute);
        for (UINT Case = 0; Case < CASES; ++Case)
        {
            TestCase(Enumerator, Processor, Case);
            if (Bound)
                Context->Dispatch(1, 1, 1);
        }
        if (Bound)
            CheckCompute(&Compute, CASES);
    }

Done:
    Context->ClearState();
    DROP(Compute.Shader);
    DROP(Compute.Constants);
    DROP(Compute.Values);
    DROP(Compute.Readback);
    DROP(Compute.Texture);
    DROP(Compute.Srv);
    DROP(Compute.Sampler);
    DROP(Compute.Uav);
    DROP(Processor);
    DROP(Enumerator);
    DROP(VideoContext1);
    DROP(VideoContext);
    DROP(Video);
    DROP(Context);
    DROP(Device);
}
